#include "WarehouseLocationSnapshot.h"
#include "WarehouseJsonHttpClient.h"

#include "Async/Async.h"
#include "HttpModule.h"
#include "Interfaces/IHttpResponse.h"
#include "Misc/DateTime.h"
#include <cstring>
#include <string_view>
THIRD_PARTY_INCLUDES_START
#include "rapidjson/memorystream.h"
#include "rapidjson/reader.h"
THIRD_PARTY_INCLUDES_END

const FWarehouseLocationStock* FWarehouseLocationSnapshot::FindByCode(const FString& Code) const
{
    const int32* Index = ByCode.Find(FStringView(Code));
    return Index && *Index != INDEX_NONE ? &Locations[*Index] : nullptr;
}

const FWarehouseLocationStock* FWarehouseLocationSnapshot::FindById(const FString& Id) const
{
    const int32* Index = ById.Find(FStringView(Id));
    return Index ? &Locations[*Index] : nullptr;
}

struct FWarehouseLocationSnapshotBuilder
{
    static bool Append(FWarehouseLocationSnapshot& Data, FWarehouseLocationStock&& Row)
    {
        if (const FWarehouseLocationStock* Existing = Data.FindById(Row.Id))
        {
            return Existing->Code == Row.Code && Existing->AreaId == Row.AreaId &&
                Existing->Quantity == Row.Quantity && Existing->State == Row.State;
        }
        const int32 Index = Data.Locations.Add(MoveTemp(Row));
        const FWarehouseLocationStock& Stored = Data.Locations[Index];
        Data.ById.Add(FStringView(Stored.Id), Index);
        // Distinct WMS IDs can share a code. Only the ID is safe to use for those rows.
        int32& CodeIndex = Data.ByCode.FindOrAdd(FStringView(Stored.Code), Index);
        if (CodeIndex != Index) CodeIndex = INDEX_NONE;
        return true;
    }
};

namespace
{
constexpr int64 MaxBytes = 768ll * 1024 * 1024;
constexpr int32 BlockSize = 256 * 1024;

// Keep fixed-size blocks instead of repeatedly reallocating a multi-hundred-MB response.
struct FResponseBody
{
    TArray<TArray<uint8>> Blocks;
    int64 Size = 0;
    bool bOverflow = false;

    void Append(const uint8* Source, int64& Length)
    {
        if (Length < 0 || Length > MaxBytes - Size || bOverflow)
        {
            bOverflow = true;
            Length = 0;
            return;
        }
        Size += Length;
        for (int64 Remaining = Length; Remaining > 0;)
        {
            if (Blocks.IsEmpty() || Blocks.Last().Num() == BlockSize)
            {
                Blocks.AddDefaulted_GetRef().Reserve(BlockSize);
            }
            TArray<uint8>& Tail = Blocks.Last();
            const int32 Count = int32(FMath::Min<int64>(Remaining, BlockSize - Tail.Num()));
            Tail.Append(Source, Count);
            Remaining -= Count;
            Source += Count;
        }
    }
};

class FResponseReader
{
public:
    using Ch = char;
    explicit FResponseReader(FResponseBody& Body) : Blocks(Body.Blocks) { LoadBlock(); }
    char Peek() const { return Cursor ? *Cursor : '\0'; }
    char Take()
    {
        if (!Cursor) return '\0';
        const char Value = *Cursor++;
        if (Cursor == End)
        {
            Consumed += Blocks[Index].Num();
            Blocks[Index++].Empty();
            LoadBlock();
        }
        return Value;
    }
    size_t Tell() const { return Consumed + (Cursor ? size_t(Cursor - Begin) : 0); }
    Ch* PutBegin() { return nullptr; }
    void Put(Ch) {}
    size_t PutEnd(Ch*) { return 0; }

private:
    void LoadBlock()
    {
        Begin = Cursor = Blocks.IsValidIndex(Index) ? reinterpret_cast<const char*>(Blocks[Index].GetData()) : nullptr;
        End = Cursor ? Cursor + Blocks[Index].Num() : nullptr;
    }
    TArray<TArray<uint8>>& Blocks;
    const char* Begin = nullptr;
    const char* Cursor = nullptr;
    const char* End = nullptr;
    size_t Consumed = 0;
    int32 Index = 0;
};

bool ValidId(FStringView Id)
{
    if (Id.IsEmpty() || Id.Len() > 19 || Id[0] == '0' ||
        (Id.Len() == 19 && Id.Compare(TEXT("9223372036854775807")) > 0)) return false;
    for (TCHAR C : Id) if (C < '0' || C > '9') return false;
    return true;
}

// SAX extracts only identity and stock. Unused location attributes never become allocated DOM nodes.
struct FLocationHandler : rapidjson::BaseReaderHandler<rapidjson::UTF8<>, FLocationHandler>
{
    enum class EContext : uint8 { Root, Locations, Row, Stock, Ignore };
    enum class EField : uint8 { Other, Warehouse, ReadAt, Locations, Next, Id, Code, Area, Stock, Count, Quantity };
    FWarehouseLocationSnapshot& Out;
    TArray<EContext, TInlineAllocator<8>> Stack;
    EField Field = EField::Other;
    FWarehouseLocationStock Row;
    TOptional<int64> RecordCount;
    bool bQuantity = false;
    bool bStock = false;
    bool bRows = false;
    bool bLastPage = false;
    FString Error;

    explicit FLocationHandler(FWarehouseLocationSnapshot& Snapshot) : Out(Snapshot) {}
    bool Fail(const TCHAR* Why) { Error = Why; return false; }
    bool Key(const char* Bytes, rapidjson::SizeType Length, bool)
    {
        const std::string_view KeyName(Bytes, Length);
        Field = EField::Other;
        switch (Stack.Last())
        {
        case EContext::Root:
            if (KeyName == "warehouse_id") Field = EField::Warehouse;
            else if (KeyName == "source_read_at_utc") Field = EField::ReadAt;
            else if (KeyName == "locations") Field = EField::Locations;
            else if (KeyName == "next_after_location_id") Field = EField::Next;
            break;
        case EContext::Row:
            if (KeyName == "location_id") Field = EField::Id;
            else if (KeyName == "location_code") Field = EField::Code;
            else if (KeyName == "warehouse_area_id") Field = EField::Area;
            else if (KeyName == "inventory") Field = EField::Stock;
            break;
        case EContext::Stock:
            if (KeyName == "quantity") Field = EField::Quantity;
            else if (KeyName == "inventory_record_count") Field = EField::Count;
            break;
        default: break;
        }
        return true;
    }
    bool Container(bool bObject)
    {
        if (Stack.Num() >= 64) return Fail(TEXT("snapshot_nesting_limit"));
        EContext Next = EContext::Ignore;
        if (Stack.IsEmpty())
        {
            if (!bObject) return Fail(TEXT("invalid_snapshot_root"));
            Next = EContext::Root;
        }
        else if (Field == EField::Locations && !bObject && !bRows)
        {
            bRows = true;
            Next = EContext::Locations;
        }
        else if (Stack.Last() == EContext::Locations && bObject)
        {
            Row = {};
            RecordCount.Reset();
            bQuantity = bStock = false;
            Next = EContext::Row;
        }
        else if (Field == EField::Stock && bObject && !bStock)
        {
            bStock = true;
            Next = EContext::Stock;
        }
        else if (Field != EField::Other || Stack.Last() == EContext::Locations)
            return Fail(TEXT("invalid_snapshot_field"));
        Field = EField::Other;
        Stack.Add(Next);
        return true;
    }
    bool StartArray() { return Container(false); }
    bool StartObject() { return Container(true); }
    bool EndArray(rapidjson::SizeType) { Stack.Pop(EAllowShrinking::No); Field = EField::Other; return true; }
    bool EndObject(rapidjson::SizeType)
    {
        const EContext End = Stack.Pop(EAllowShrinking::No);
        Field = EField::Other;
        if (End != EContext::Row) return true;
        if (!ValidId(Row.Id) || Row.Code.IsEmpty() || !RecordCount.IsSet() || !bQuantity ||
            (RecordCount.GetValue() == 0 && Row.Quantity.Get(0) != 0)) return Fail(TEXT("invalid_snapshot_row"));
        if (Row.Quantity.IsSet() && Row.Quantity.GetValue() > 0) Row.State = EGHSInventoryState::Occupied;
        else if (Row.Quantity.IsSet() ? Row.Quantity.GetValue() == 0 : RecordCount.GetValue() == 0)
            Row.State = EGHSInventoryState::Empty;
        return FWarehouseLocationSnapshotBuilder::Append(Out, MoveTemp(Row)) || Fail(TEXT("conflicting_location_id"));
    }
    bool Ignored()
    {
        return (!Stack.IsEmpty() && Field == EField::Other && Stack.Last() != EContext::Locations) ||
            Fail(Field == EField::Next ? TEXT("incomplete_snapshot_cursor") : TEXT("invalid_snapshot_field"));
    }
    bool String(const char* Bytes, rapidjson::SizeType Length, bool)
    {
        FString* Target = nullptr;
        switch (Field)
        {
        case EField::Warehouse: Target = &Out.WarehouseId; break;
        case EField::ReadAt: Target = &Out.SourceReadAtUtc; break;
        case EField::Id: Target = &Row.Id; break;
        case EField::Code: Target = &Row.Code; break;
        case EField::Area: Target = &Row.AreaId; break;
        default: return Ignored();
        }
        if (!Target->IsEmpty() || Length == 0 || Length > 1024 || std::memchr(Bytes, 0, Length))
            return Fail(TEXT("invalid_snapshot_identity"));
        const auto Converted = StringCast<TCHAR>(reinterpret_cast<const UTF8CHAR*>(Bytes), int32(Length));
        *Target = FString(Converted.Length(), Converted.Get());
        return true;
    }
    bool Null()
    {
        if (Field == EField::Next && !bLastPage) { bLastPage = true; return true; }
        if (Field == EField::Quantity && !bQuantity) { bQuantity = true; return true; }
        if (Field == EField::Area) return true;
        return Ignored();
    }
    bool Int64(int64 Value)
    {
        if (Field == EField::Count && Value >= 0 && !RecordCount.IsSet()) { RecordCount = Value; return true; }
        if (Field == EField::Quantity && !bQuantity) { bQuantity = true; Row.Quantity = Value; return true; }
        return Ignored();
    }
    bool Int(int Value) { return Int64(Value); }
    bool Uint(unsigned Value) { return Int64(Value); }
    bool Uint64(uint64 Value) { return Value <= MAX_int64 ? Int64(int64(Value)) : Ignored(); }
    bool Double(double Value)
    {
        if (Value >= -9007199254740991. && Value <= 9007199254740991. && FMath::FloorToDouble(Value) == Value)
            return Int64(int64(Value));
        return Ignored();
    }
    bool Bool(bool) { return Ignored(); }
};

template<typename StreamType>
FWarehouseLocationSnapshotResult ParseStream(StreamType& Stream, size_t Size, const FString& ExpectedId)
{
    FWarehouseLocationSnapshotResult Result;
    Result.Status = 200;
    TSharedPtr<FWarehouseLocationSnapshot> Snapshot = MakeShareable(new FWarehouseLocationSnapshot,
        [](FWarehouseLocationSnapshot* Data)
        {
            if (IsInGameThread() && !IsEngineExitRequested())
                AsyncTask(ENamedThreads::AnyBackgroundThreadNormalTask, [Data] { delete Data; });
            else delete Data;
        });
    FLocationHandler Handler(*Snapshot);
    rapidjson::Reader Reader;
    FDateTime ReadAt;
    if (!Reader.Parse<rapidjson::kParseValidateEncodingFlag>(Stream, Handler) || Stream.Tell() != Size)
        Result.Error = Handler.Error.IsEmpty() ? TEXT("invalid_snapshot_json") : Handler.Error;
    else if (!Handler.bRows || !Handler.bLastPage || Snapshot->WarehouseId != ExpectedId ||
        !FDateTime::ParseIso8601(*Snapshot->SourceReadAtUtc, ReadAt)) Result.Error = TEXT("invalid_snapshot_envelope");
    else Result.Snapshot = MoveTemp(Snapshot);
    return Result;
}
}

FWarehouseLocationSnapshotResult WarehouseLocationSnapshot::Parse(TConstArrayView<uint8> Utf8, const FString& WarehouseId)
{
    if (Utf8.IsEmpty()) return {nullptr, TEXT("invalid_snapshot_json"), 200};
    rapidjson::MemoryStream Stream(reinterpret_cast<const char*>(Utf8.GetData()), Utf8.Num());
    return ParseStream(Stream, Utf8.Num(), WarehouseId);
}

FHttpRequestPtr WarehouseLocationSnapshot::Fetch(const FString& Origin, const FString& WarehouseId,
    const FString& BearerToken, TFunction<void(FWarehouseLocationSnapshotResult)> OnComplete)
{
    check(IsInGameThread());
    if (!Origin.StartsWith(TEXT("https://")) || !ValidId(WarehouseId) ||
        BearerToken.Contains(TEXT("\r")) || BearerToken.Contains(TEXT("\n")))
    {
        AsyncTask(ENamedThreads::GameThread, [OnComplete = MoveTemp(OnComplete)] { OnComplete({nullptr, TEXT("invalid_http_request")}); });
        return nullptr;
    }
    const FHttpRequestRef Http = FHttpModule::Get().CreateRequest();
    Http->SetURL(Origin / TEXT("v1/warehouses") / WarehouseId / TEXT("locations?limit=-1&include_inventory=true"));
    Http->SetVerb(TEXT("GET"));
    Http->SetHeader(TEXT("Accept"), TEXT("application/json"));
    if (!BearerToken.IsEmpty()) Http->SetHeader(TEXT("Authorization"), TEXT("Bearer ") + BearerToken);
    Http->SetTimeout(180.f);
    Http->SetActivityTimeout(180.f);
    Http->SetDelegateThreadPolicy(EHttpRequestDelegateThreadPolicy::CompleteOnHttpThread);
    const auto Body = MakeShared<FResponseBody>();
    const bool bStreaming = Http->SetResponseBodyReceiveStreamDelegateV2(FHttpRequestStreamDelegateV2::CreateLambda(
        [Body](void* Bytes, int64& Length) { Body->Append(static_cast<const uint8*>(Bytes), Length); }));
    if (!bStreaming)
    {
        AsyncTask(ENamedThreads::GameThread, [OnComplete = MoveTemp(OnComplete)] { OnComplete({nullptr, TEXT("response_stream_unavailable")}); });
        return nullptr;
    }
    const auto Claimed = MakeShared<TAtomic<bool>>(false);
    const double Start = FPlatformTime::Seconds();
    auto Finish = [Claimed, Body, WarehouseId, Start, OnComplete = MoveTemp(OnComplete)](
        FHttpRequestPtr Request, FHttpResponsePtr Response, bool bConnected)
    {
        if (Claimed->Exchange(true)) return;
        const int32 Status = Response ? Response->GetResponseCode() : 0;
        const EHttpFailureReason Failure = Request ? Request->GetFailureReason() : EHttpFailureReason::Other;
        const double RetryAfter = Response ? WarehouseJson::RetryDelay(Response->GetHeader(TEXT("Retry-After"))) : 0;
        Async(EAsyncExecution::ThreadPool, [Body, WarehouseId, Start, OnComplete, Status, Failure, bConnected, RetryAfter]
        {
            const double ParseStart = FPlatformTime::Seconds();
            const int64 Size = Body->Size;
            FWarehouseLocationSnapshotResult Result;
            if (Body->bOverflow) Result.Error = TEXT("response_too_large");
            else if (Failure == EHttpFailureReason::Cancelled) Result.Error = TEXT("cancelled");
            else if (Failure == EHttpFailureReason::TimedOut) Result.Error = TEXT("timeout");
            else if (Status != 0 && Status != 200) Result.Error = FString::Printf(TEXT("http_%d"), Status);
            else if (!bConnected || Status == 0) Result.Error = TEXT("connection_failed");
            else
            {
                FResponseReader Stream(*Body);
                Result = ParseStream(Stream, size_t(Size), WarehouseId);
            }
            Body->Blocks.Empty(); // Release remaining chunks on parse or transport failure.
            Result.Status = Status;
            Result.RetryAfterSeconds = RetryAfter;
            UE_LOG(LogTemp, Display, TEXT("Warehouse scene snapshot warehouse=%s http=%d bytes=%lld rows=%d httpMs=%.0f parseMs=%.0f result=%s"),
                *WarehouseId, Status, Size, Result.Snapshot ? Result.Snapshot->Locations.Num() : 0,
                (ParseStart - Start) * 1000., (FPlatformTime::Seconds() - ParseStart) * 1000.,
                Result.Error.IsEmpty() ? TEXT("ok") : *Result.Error);
            AsyncTask(ENamedThreads::GameThread, [OnComplete, Result = MoveTemp(Result)]() mutable { OnComplete(MoveTemp(Result)); });
        });
    };
    Http->OnProcessRequestComplete().BindLambda(Finish);
    if (!Http->ProcessRequest()) Finish(Http, nullptr, false);
    return Http;
}
