#include "GHSInventoryApi.h"

#include "Dom/JsonObject.h"
#include "Misc/ConfigCacheIni.h"
#include "WarehouseJsonHttpClient.h"
#include "Serialization/JsonSerializer.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Tests/GHSAutomationTestFlags.h"
#endif

namespace
{
bool ValidLocationId(const FString& Id)
{
    constexpr TCHAR MaxId[] = TEXT("9223372036854775807");
    if (Id.IsEmpty() || Id[0] == TEXT('0') || Id.Len() > 19 || (Id.Len() == 19 && Id.Compare(MaxId) > 0))
    {
        return false;
    }
    for (const TCHAR Digit : Id)
    {
        if (Digit < TEXT('0') || Digit > TEXT('9')) return false;
    }
    return true;
}

struct FInventoryQuery
{
    FString Operation;
    FString LocationId;
    FString Cursor = TEXT("0");
    int32 Limit = 100;
};

FString RelativePath(const FJsonObject& Command, FInventoryQuery& Query)
{
    const FString Base = TEXT("/v1/warehouses/108/");
    Command.TryGetStringField(TEXT("operation"), Query.Operation);
    if (Query.Operation == TEXT("summary")) return Base + TEXT("inventory-summary");
    if (Query.Operation == TEXT("detail"))
    {
        if (!Command.HasTypedField<EJson::String>(TEXT("locationId")) ||
            !Command.TryGetStringField(TEXT("locationId"), Query.LocationId) || !ValidLocationId(Query.LocationId)) return {};
        return Base + TEXT("locations/") + Query.LocationId + TEXT("/inventory");
    }
    if (Query.Operation != TEXT("page")) return {};

    double Limit = 100;
    if (Command.HasField(TEXT("limit")) &&
        (!Command.HasTypedField<EJson::Number>(TEXT("limit")) || !Command.TryGetNumberField(TEXT("limit"), Limit) ||
         !FMath::IsFinite(Limit) || Limit < 1 || Limit > 500 || int32(Limit) != Limit)) return {};

    Query.Limit = int32(Limit);
    if (Command.HasField(TEXT("cursor")) &&
        (!Command.HasTypedField<EJson::String>(TEXT("cursor")) || !Command.TryGetStringField(TEXT("cursor"), Query.Cursor))) return {};
    FString Path = Base + FString::Printf(TEXT("locations?include_inventory=true&limit=%d"), Query.Limit);
    if (Query.Cursor == TEXT("0")) return Path;
    return ValidLocationId(Query.Cursor) ? Path + TEXT("&after_location_id=") + Query.Cursor : FString();
}

bool MatchesPage(const FInventoryQuery& Query, const FJsonObject& Data)
{
    const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
    if (!Data.TryGetArrayField(TEXT("locations"), Rows) || Rows->Num() > Query.Limit) return false;
    FString Previous = Query.Cursor;
    for (const auto& Value : *Rows)
    {
        const TSharedPtr<FJsonObject>* Row = nullptr;
        FString Id;
        if (!Value || !Value->TryGetObject(Row) || !Row || !Row->IsValid() ||
            !(*Row)->HasTypedField<EJson::String>(TEXT("location_id")) ||
            !(*Row)->TryGetStringField(TEXT("location_id"), Id) || !ValidLocationId(Id) ||
            Id.Len() < Previous.Len() || (Id.Len() == Previous.Len() && Id.Compare(Previous) <= 0)) return false;
        Previous = MoveTemp(Id);
    }
    if (Data.HasTypedField<EJson::Null>(TEXT("next_after_location_id"))) return true;
    FString Next;
    return !Rows->IsEmpty() && Data.HasTypedField<EJson::String>(TEXT("next_after_location_id")) &&
           Data.TryGetStringField(TEXT("next_after_location_id"), Next) && Next == Previous;
}

TSharedRef<FJsonObject> Envelope(const FString& RequestId, int32 Status, const FString& Error,
                                const TSharedPtr<FJsonObject>& Data = nullptr, double RetryAfter = 0)
{
    const auto Result = MakeShared<FJsonObject>();
    Result->SetStringField(TEXT("requestId"), RequestId);
    Result->SetBoolField(TEXT("ok"), Error.IsEmpty());
    Result->SetNumberField(TEXT("status"), Status);
    Result->SetNumberField(TEXT("retryAfter"), RetryAfter);
    Result->SetStringField(TEXT("error"), Error);
    if (Data) Result->SetObjectField(TEXT("data"), Data);
    else Result->SetField(TEXT("data"), MakeShared<FJsonValueNull>());
    return Result;
}

TSharedRef<FJsonObject> ReadResponse(const FString& Id, const FInventoryQuery& Query, const FWarehouseJsonHttpResult& Response)
{
    const auto& Data = Response.Data;
    const int32 Status = Response.Status;
    if (!Response.Error.IsEmpty())
    {
        FString Code;
        const TSharedPtr<FJsonObject>* Detail = nullptr;
        if (Data && Data->TryGetObjectField(TEXT("detail"), Detail) && Detail && Detail->IsValid())
            (*Detail)->TryGetStringField(TEXT("code"), Code);
        return Envelope(Id, Status, Code.IsEmpty() ? Response.Error : Code, Data, Response.RetryAfterSeconds);
    }
    FString WarehouseId;
    if (!Data || !Data->TryGetStringField(TEXT("warehouse_id"), WarehouseId) || WarehouseId != TEXT("108"))
        return Envelope(Id, Status, TEXT("invalid_warehouse_response"));
    if (Query.Operation == TEXT("page") && !MatchesPage(Query, *Data))
        return Envelope(Id, Status, TEXT("invalid_locations_response"));
    if (Query.Operation != TEXT("page"))
    {
        const TSharedPtr<FJsonObject>* Inventory = nullptr;
        if (!Data->TryGetObjectField(TEXT("inventory"), Inventory) || !Inventory || !Inventory->IsValid())
            return Envelope(Id, Status, TEXT("invalid_inventory_response"));
        FString ReceivedId;
        if (Query.Operation == TEXT("detail") && (!(*Inventory)->HasTypedField<EJson::String>(TEXT("location_id")) ||
            !(*Inventory)->TryGetStringField(TEXT("location_id"), ReceivedId) || ReceivedId != Query.LocationId))
            return Envelope(Id, Status, TEXT("invalid_location_response"));
    }
    return Envelope(Id, Status, FString(), Data);
}
}

FGHSInventoryApi::FGHSInventoryApi(FOnResponse InOnResponse)
    : Origin(TEXT("https://pro-22122.iyunquna.com")), OnResponse(MoveTemp(InOnResponse)), Http(MakeShared<FWarehouseJsonHttpClient>())
{
    FString Configured;
    if (GConfig && GConfig->GetString(TEXT("GHS.Inventory"), TEXT("BaseUrl"), Configured, GGameIni))
    {
        Origin = Configured.TrimStartAndEnd();
        Origin.RemoveFromEnd(TEXT("/"));
    }
}

void FGHSInventoryApi::Request(const FJsonObject& Command)
{
    FString Id;
    if (!Command.HasTypedField<EJson::String>(TEXT("requestId")) ||
        !Command.TryGetStringField(TEXT("requestId"), Id) || Id.IsEmpty() || Id.Len() > 128) return;
    FInventoryQuery Query;
    const FString Path = RelativePath(Command, Query);
    if (Path.IsEmpty())
    {
        OnResponse(Query.Operation, Envelope(Id, 400, TEXT("invalid_request")));
        return;
    }
    Http->Get(Id, Origin + Path, [Weak = AsWeak(), Id, Query](FWarehouseJsonHttpResult Response)
    {
        if (const auto Self = Weak.Pin())
            Self->OnResponse(Query.Operation, ReadResponse(Id, Query, Response));
    });
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSInventoryApiTest, "GHS.Inventory.Live.ReadProtocol",
    GHSAutomationTests::ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FGHSInventoryApiTest::RunTest(const FString&)
{
    FJsonObject Command;
    Command.SetStringField(TEXT("operation"), TEXT("page"));
    Command.SetNumberField(TEXT("limit"), 20);
    FInventoryQuery Query;
    TestEqual(TEXT("First page is bounded and includes inventory"), RelativePath(Command, Query),
        FString(TEXT("/v1/warehouses/108/locations?include_inventory=true&limit=20")));
    Command.SetStringField(TEXT("cursor"), TEXT("9007199254740993"));
    TestTrue(TEXT("Cursor retains integer precision"), RelativePath(Command, Query).EndsWith(TEXT("&after_location_id=9007199254740993")));
    Command.SetNumberField(TEXT("limit"), -1);
    TestTrue(TEXT("Unbounded query rejected"), RelativePath(Command, Query).IsEmpty());
    Command.SetStringField(TEXT("operation"), TEXT("detail"));
    Command.SetStringField(TEXT("locationId"), TEXT("1/other"));
    TestTrue(TEXT("Only location identifiers are accepted"), RelativePath(Command, Query).IsEmpty());
    Command.SetStringField(TEXT("locationId"), TEXT("3862165"));
    TestEqual(TEXT("Detail targets warehouse 108"), RelativePath(Command, Query), FString(TEXT("/v1/warehouses/108/locations/3862165/inventory")));
    TSharedPtr<FJsonObject> Page;
    const FString Body = TEXT("{\"locations\":[{\"location_id\":\"9007199254740994\"}],\"next_after_location_id\":\"9007199254740994\"}");
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Body), Page)) return false;
    TestTrue(TEXT("Page advances requested cursor"), MatchesPage(Query,*Page));
    Page->SetStringField(TEXT("next_after_location_id"), Query.Cursor);
    TestFalse(TEXT("Wrong continuation rejected"), MatchesPage(Query,*Page));
    Page->SetField(TEXT("next_after_location_id"), MakeShared<FJsonValueNull>());
    TestTrue(TEXT("Final page may terminate with null"), MatchesPage(Query,*Page));
    Query.Cursor = TEXT("9007199254740994");
    TestFalse(TEXT("Already consumed row rejected"), MatchesPage(Query,*Page));
    FWarehouseJsonHttpResult Failure{503,TEXT("http_503")};
    auto Unavailable = ReadResponse(TEXT("test"),Query,Failure);
    TestFalse(TEXT("HTTP 503 never masquerades as zero inventory"), Unavailable->GetBoolField(TEXT("ok")));
    TestTrue(TEXT("Missing business data stays null"), Unavailable->HasTypedField<EJson::Null>(TEXT("data")));
    return true;
}
#endif
