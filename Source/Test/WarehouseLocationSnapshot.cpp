#include "WarehouseLocationSnapshot.h"
#include "WarehouseJsonHttpClient.h"

#include "Async/Async.h"
#include "HttpModule.h"
#include "Interfaces/IHttpResponse.h"
#include "Misc/DateTime.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "Dom/JsonObject.h"
#include "Algo/BinarySearch.h"
#include "Algo/IsSorted.h"
#include "Algo/AllOf.h"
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
    static void IndexPages(FWarehouseLocationSnapshot& Data)
    {
        Data.PageOrder.Reserve(Data.Locations.Num());
        for (int32 I=0; I<Data.Locations.Num(); ++I) Data.PageOrder.Add(I);
        auto Less=[&](int32 A,int32 B)
        {
            const FString& X=Data.Locations[A].Id;
            const FString& Y=Data.Locations[B].Id;
            return X.Len()==Y.Len() ? X<Y : X.Len()<Y.Len();
        };
        if (!Algo::IsSorted(Data.PageOrder, Less)) Data.PageOrder.Sort(Less);
        // Partition the sorted IDs once, so every filtered page stays a bounded
        // read even for sparse states in a large warehouse. No duplicate JSON.
        for (const int32 Index:Data.PageOrder)
            Data.StatePageOrder[static_cast<uint8>(Data.Locations[Index].State)].Add(Index);
    }
    static bool Open(FWarehouseLocationSnapshotResult& Result, const FString& Path)
    {
        TSharedPtr<FArchive> Reader=MakeShareable(IFileManager::Get().CreateFileReader(*Path));
        if (!Reader) return false;
        ConstCastSharedPtr<FWarehouseLocationSnapshot>(Result.Snapshot)->Backing=MoveTemp(Reader);
        return true;
    }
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

TSharedPtr<FJsonObject> FWarehouseLocationSnapshot::ReadRow(const FWarehouseLocationStock& Row, TArray<UTF8CHAR>& Bytes) const
{
    if (!Backing) return {};
    Bytes.SetNumUninitialized(Row.JsonSize);
    {
        FScopeLock Lock(&ReadLock);
        Backing->Seek(Row.JsonStart);
        Backing->Serialize(Bytes.GetData(),Bytes.Num());
        if (Backing->IsError()) return {};
    }
    const auto String=StringCast<TCHAR>(Bytes.GetData(),Bytes.Num());
    return WarehouseJson::ParseObject(FString(String.Length(),String.Get()));
}

TSharedRef<FJsonObject> FWarehouseLocationSnapshot::SourceEnvelope() const
{
    auto Data=MakeShared<FJsonObject>();
    Data->SetStringField(TEXT("warehouse_id"),WarehouseId);
    Data->SetStringField(TEXT("source_read_at_utc"),SourceReadAtUtc);
    Data->SetStringField(TEXT("source_mode"),SourceMode);
    Data->SetStringField(TEXT("freshness_status"),Freshness);
    if (!SourcePartition.IsEmpty()) Data->SetStringField(TEXT("source_partition"),SourcePartition);
    if (!CompleteThrough.IsEmpty()) Data->SetStringField(TEXT("complete_through_utc"),CompleteThrough);
    else Data->SetField(TEXT("complete_through_utc"),MakeShared<FJsonValueNull>());
    return Data;
}

TSharedPtr<FJsonObject> FWarehouseLocationSnapshot::Location(const FString& Id) const
{
    const auto* Row=FindById(Id);
    if (!Row) return {};
    TArray<UTF8CHAR> Bytes;
    auto Object=ReadRow(*Row,Bytes);
    if (!Object) return {};
    auto Data=SourceEnvelope();
    Data->SetObjectField(TEXT("location"),MoveTemp(Object));
    return Data;
}

TSharedPtr<FJsonObject> FWarehouseLocationSnapshot::Page(const FString& Cursor, int32 Limit,
    TOptional<EGHSInventoryState> StateFilter) const
{
    if (!Backing || Limit<1 || Limit>500) return {};
    const int32 StateIndex=StateFilter.IsSet() ? static_cast<uint8>(StateFilter.GetValue()) : 0;
    if (StateIndex>=UE_ARRAY_COUNT(StatePageOrder)) return {};
    const TArray<int32>& Order=StateFilter.IsSet() ? StatePageOrder[StateIndex] : PageOrder;
    const int32 First=Algo::UpperBoundBy(Order,Cursor,
        [this](int32 Index)->const FString& { return Locations[Index].Id; },
        [](const FString& X,const FString& Y){return X.Len()==Y.Len() ? X<Y : X.Len()<Y.Len();});
    const int32 End=FMath::Min(First+Limit,Order.Num());
    TArray<TSharedPtr<FJsonValue>> Rows;
    TArray<UTF8CHAR> Bytes;
    for (int32 I=First; I<End; ++I)
    {
        auto Object=ReadRow(Locations[Order[I]],Bytes);
        if (!Object) return {};
        Rows.Add(MakeShared<FJsonValueObject>(MoveTemp(Object)));
    }
    auto Data=SourceEnvelope();
    Data->SetArrayField(TEXT("locations"),MoveTemp(Rows));
    if (End<Order.Num()) Data->SetStringField(TEXT("next_after_location_id"),Locations[Order[End-1]].Id);
    else Data->SetField(TEXT("next_after_location_id"),MakeShared<FJsonValueNull>());
    return Data;
}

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

// Buffered read for reopening a previous session's snapshot without allocating the entire file.
class FArchiveReader
{
public:
    using Ch=char;
    explicit FArchiveReader(FArchive& In) : Input(In), Size(In.TotalSize()) { Refill(); }
    char Peek() const { return Cursor<Count ? Buffer[Cursor] : 0; }
    char Take()
    {
        if (Cursor>=Count) return 0;
        char Value=Buffer[Cursor++];
        if (Cursor==Count) Refill();
        return Value;
    }
    size_t Tell() const { return Start+Cursor; }
    Ch* PutBegin() { return nullptr; }
    size_t PutEnd(Ch*) { return 0; }
    void Put(Ch) {}
private:
    void Refill()
    {
        Start+=Count;
        Cursor=0;
        Count=static_cast<int32>(FMath::Min<int64>(Size-Start,BlockSize));
        if (Count)
        {
            Buffer.SetNumUninitialized(Count,EAllowShrinking::No);
            Input.Serialize(Buffer.GetData(),Count);
            if (Input.IsError()) Count=0;
        }
    }
    FArchive& Input;
    int64 Size, Start=0;
    int32 Cursor=0,Count=0;
    TArray<char> Buffer;
};

bool ValidId(FStringView Id)
{
    if (Id.IsEmpty() || Id.Len() > 19 || Id[0] == '0' ||
        (Id.Len() == 19 && Id.Compare(TEXT("9223372036854775807")) > 0)) return false;
    for (TCHAR C : Id) if (C < '0' || C > '9') return false;
    return true;
}

// SAX extracts only identity and stock. Unused location attributes never become allocated DOM nodes.
template<class StreamType>
struct FLocationHandler : rapidjson::BaseReaderHandler<rapidjson::UTF8<>, FLocationHandler<StreamType>>
{
    enum class EContext : uint8 { Root, Locations, Row, Stock, Ignore };
    enum class EField : uint8 { Other, Warehouse, ReadAt, Mode, Partition, Freshness, Complete, Locations, Next, Id, Code, Area, Stock, Count, Quantity,
        SkuCount, Available, Allocated, Frozen, WaitIn, WaitOut, UpdatedAt, RowWarehouse };
    FWarehouseLocationSnapshot& Out;
    const StreamType& Stream;
    FString ExpectedWarehouse;
    bool Strict;
    TArray<EContext, TInlineAllocator<8>> Stack;
    EField Field = EField::Other;
    FWarehouseLocationStock Row;
    TOptional<int64> RecordCount;
    int64 SkuCount = 0;
    uint8 StockFields = 0;
    bool HasNonzeroAmount = false;
    bool HasCompleteThrough = false;
    bool bQuantity = false;
    bool bStock = false;
    bool bRows = false;
    bool bLastPage = false;
    FString Error;

    FLocationHandler(FWarehouseLocationSnapshot& Snapshot, const StreamType& Input, const FString& Warehouse,bool ValidatePages)
        : Out(Snapshot), Stream(Input), ExpectedWarehouse(Warehouse), Strict(ValidatePages) {}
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
            else if (KeyName == "source_mode") Field = EField::Mode;
            else if (KeyName == "source_partition") Field = EField::Partition;
            else if (KeyName == "freshness_status") Field = EField::Freshness;
            else if (KeyName == "complete_through_utc") Field = EField::Complete;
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
            else if (Strict)
            {
                if (KeyName=="sku_count") Field=EField::SkuCount;
                else if (KeyName=="available_quantity") Field=EField::Available;
                else if (KeyName=="allocation_quantity") Field=EField::Allocated;
                else if (KeyName=="freeze_quantity") Field=EField::Frozen;
                else if (KeyName=="wait_move_in_quantity") Field=EField::WaitIn;
                else if (KeyName=="wait_move_out_quantity") Field=EField::WaitOut;
                else if (KeyName=="inventory_updated_at_utc8") Field=EField::UpdatedAt;
                if (Field>=EField::SkuCount && Field<=EField::UpdatedAt)
                    StockFields|=1u<<(static_cast<uint8>(Field)-static_cast<uint8>(EField::SkuCount));
            }
            break;
        default: break;
        }
        if (Strict && KeyName=="warehouse_id" && (Stack.Last()==EContext::Row || Stack.Last()==EContext::Stock))
            Field=EField::RowWarehouse;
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
            Row.JsonStart = static_cast<int32>(Stream.Tell())-1;
            RecordCount.Reset();
            bQuantity = bStock = false;
            StockFields=0;
            SkuCount=0;
            HasNonzeroAmount=false;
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
        Row.JsonSize = static_cast<int32>(Stream.Tell())-Row.JsonStart;
        if (!ValidId(Row.Id) || Row.Code.IsEmpty() || !RecordCount.IsSet() || !bQuantity ||
            (RecordCount.GetValue() == 0 && Row.Quantity.Get(0) != 0)) return Fail(TEXT("invalid_snapshot_row"));
        if (Strict && (StockFields!=0x7f || SkuCount>RecordCount.GetValue() ||
            (RecordCount.GetValue()==0 && HasNonzeroAmount))) return Fail(TEXT("invalid_snapshot_inventory"));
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
        case EField::Mode: Target = &Out.SourceMode; break;
        case EField::Partition: Target = &Out.SourcePartition; break;
        case EField::Freshness: Target = &Out.Freshness; break;
        case EField::Complete: Target = &Out.CompleteThrough; HasCompleteThrough=true; break;
        case EField::UpdatedAt: return true;
        case EField::RowWarehouse:
            return std::string_view(Bytes,Length)==TCHAR_TO_UTF8(*ExpectedWarehouse) || Fail(TEXT("invalid_warehouse_response"));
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
        if (Field==EField::Complete) { HasCompleteThrough=true; return true; }
        if (Field==EField::Area || Field==EField::Partition || Field==EField::RowWarehouse ||
            (Field>=EField::Available && Field<=EField::UpdatedAt)) return true;
        return Ignored();
    }
    bool Int64(int64 Value)
    {
        if (Strict && Field!=EField::Other && (Value < -9007199254740991ll || Value > 9007199254740991ll)) return false;
        if (Field==EField::SkuCount && Value>=0) { SkuCount=Value; return true; }
        if (Field>=EField::Available && Field<=EField::WaitOut) { HasNonzeroAmount |= Value!=0; return true; }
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
FWarehouseLocationSnapshotResult ParseStream(StreamType& Stream, size_t Size, const FString& ExpectedId, bool ValidatePages=false)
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
    FLocationHandler<StreamType> Handler(*Snapshot,Stream,ExpectedId,ValidatePages);
    rapidjson::Reader Reader;
    FDateTime ReadAt;
    if (!Reader.Parse<rapidjson::kParseValidateEncodingFlag>(Stream, Handler) || Stream.Tell() != Size)
        Result.Error = Handler.Error.IsEmpty() ? TEXT("invalid_snapshot_json") : Handler.Error;
    else if (!Handler.bRows || !Handler.bLastPage || Snapshot->WarehouseId != ExpectedId ||
        !FDateTime::ParseIso8601(*Snapshot->SourceReadAtUtc, ReadAt)) Result.Error = TEXT("invalid_snapshot_envelope");
    else if (ValidatePages && ((Snapshot->SourceMode!=TEXT("adb") && Snapshot->SourceMode!=TEXT("odps")) ||
        (Snapshot->SourceMode==TEXT("odps") && (Snapshot->SourcePartition.Len()!=8 ||
        !Algo::AllOf(Snapshot->SourcePartition, [](TCHAR C){return C>='0' && C<='9';}))) ||
        Snapshot->Freshness.IsEmpty() || !Handler.HasCompleteThrough ||
        (!Snapshot->CompleteThrough.IsEmpty() && !FDateTime::ParseIso8601(*Snapshot->CompleteThrough,ReadAt))))
        Result.Error=TEXT("invalid_snapshot_page_source");
    else
    {
        FWarehouseLocationSnapshotBuilder::IndexPages(*Snapshot);
        Result.Snapshot = MoveTemp(Snapshot);
    }
    return Result;
}
}

FWarehouseLocationSnapshotResult WarehouseLocationSnapshot::Parse(TConstArrayView<uint8> Utf8, const FString& WarehouseId)
{
    if (Utf8.IsEmpty()) return {nullptr, TEXT("invalid_snapshot_json"), 200};
    rapidjson::MemoryStream Stream(reinterpret_cast<const char*>(Utf8.GetData()), Utf8.Num());
    return ParseStream(Stream, Utf8.Num(), WarehouseId);
}

FWarehouseLocationSnapshotResult WarehouseLocationSnapshot::LoadCached(const FString& Directory, const FString& WarehouseId)
{
    auto& Files=IFileManager::Get();
    TArray<FString> Names;
    Files.FindFiles(Names,*(Directory/TEXT("*.snapshot")),true,false);
    Names.Sort(TGreater<FString>());
    for (const FString& Name : Names)
    {
        const FString Path=Directory/Name;
        TUniquePtr<FArchive> File(Files.CreateFileReader(*Path));
        if (!File || File->TotalSize()<=0 || File->TotalSize()>MaxBytes) continue;
        FArchiveReader Stream(*File);
        auto Result=ParseStream(Stream,File->TotalSize(),WarehouseId,true);
        if (Result.Snapshot && FWarehouseLocationSnapshotBuilder::Open(Result,Path))
        {
            UE_LOG(LogTemp,Display,TEXT("Warehouse inventory cache hit warehouse=%s rows=%d"),*WarehouseId,Result.Snapshot->Locations.Num());
            return Result;
        }
    }
    return {nullptr,TEXT("inventory_cache_miss")};
}

namespace
{
FWarehouseLocationSnapshotResult PublishSnapshot(FResponseBody& Body, const FString& Directory, const FString& WarehouseId)
{
    auto& Files=IFileManager::Get();
    const FString Suffix=FGuid::NewGuid().ToString();
    const FString Temporary=Directory/(Suffix+TEXT(".tmp"));
    Files.MakeDirectory(*Directory,true);
    TUniquePtr<FArchive> Writer(Files.CreateFileWriter(*Temporary));
    if (!Writer) return {nullptr,TEXT("inventory_cache_write_failed")};
    for (auto& Block : Body.Blocks) Writer->Serialize(Block.GetData(),Block.Num());
    const bool Written=Writer->Close() && !Writer->IsError();
    Writer.Reset();
    FWarehouseLocationSnapshotResult Result;
    if (Written)
    {
        FResponseReader Stream(Body);
        Result=ParseStream(Stream,Body.Size,WarehouseId,true);
    }
    if (!Written || !Result.Snapshot)
    {
        Files.Delete(*Temporary,false,true,true);
        if (!Written) Result.Error=TEXT("inventory_cache_write_failed");
        return Result;
    }
    FDateTime ReadAt;
    FDateTime::ParseIso8601(*Result.Snapshot->SourceReadAtUtc,ReadAt);
    const FString Filename=FString::Printf(TEXT("%019lld-%s.snapshot"),ReadAt.GetTicks(),*Suffix);
    const FString Path=Directory/Filename;
    if (!Files.Move(*Path,*Temporary,false,false,false,true) || !FWarehouseLocationSnapshotBuilder::Open(Result,Path))
    {
        Files.Delete(*Temporary,false,true,true);
        return {nullptr,TEXT("inventory_cache_write_failed")};
    }
    // Retain one prior valid generation. An active reader may still hold its file.
    TArray<FString> Names;
    Files.FindFiles(Names,*(Directory/TEXT("*.snapshot")),true,false);
    Names.Sort(TGreater<FString>());
    for (int32 I=2; I<Names.Num(); ++I)
        Files.Delete(*(Directory/Names[I]),false,false,true);
    return Result;
}
}

FHttpRequestPtr WarehouseLocationSnapshot::Fetch(const FString& Origin, const FString& WarehouseId,
    const FString& BearerToken, TFunction<void(FWarehouseLocationSnapshotResult)> OnComplete, const FString& CacheDirectory)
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
    auto Finish = [Claimed, Body, WarehouseId, CacheDirectory, Start, OnComplete = MoveTemp(OnComplete)](
        FHttpRequestPtr Request, FHttpResponsePtr Response, bool bConnected)
    {
        if (Claimed->Exchange(true)) return;
        const int32 Status = Response ? Response->GetResponseCode() : 0;
        const EHttpFailureReason Failure = Request ? Request->GetFailureReason() : EHttpFailureReason::Other;
        const double RetryAfter = Response ? WarehouseJson::RetryDelay(Response->GetHeader(TEXT("Retry-After"))) : 0;
        Async(EAsyncExecution::ThreadPool, [Body, WarehouseId, CacheDirectory, Start, OnComplete, Status, Failure, bConnected, RetryAfter]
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
                Result = PublishSnapshot(*Body, CacheDirectory, WarehouseId);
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
