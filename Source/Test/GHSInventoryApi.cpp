#include "GHSInventoryApi.h"
#include "WarehouseLocationSnapshot.h"
#include "Async/Async.h"

#include "Dom/JsonObject.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "GenericPlatform/GenericPlatformHttp.h"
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
    FString WarehouseId = TEXT("108");
    FString Operation;
    FString LocationId;
    FString Cursor = TEXT("0");
    FString SourceMode, SourcePartition;
    TOptional<EGHSInventoryState> StateFilter;
    int32 Limit = 100;
    FString DatasetId, ChunkId, JobId, OrderCode;
    FWarehouseJsonRequest Http;
};

bool ValidPartition(const FString& Value)
{
    if (Value.Len()!=8) return false;
    for (const TCHAR Digit:Value) if (Digit<'0' || Digit>'9') return false;
    return true;
}

FString InventoryPath(const FJsonObject& Command, FInventoryQuery& Query)
{
    const FString Base = TEXT("/v1/warehouses/") + Query.WarehouseId + TEXT("/");
    Query.Http.TimeoutSeconds = 35.f;
    Command.TryGetStringField(TEXT("operation"), Query.Operation);
    if (Query.Operation == TEXT("summary")) return Base + TEXT("inventory-summary");
    if (Query.Operation == TEXT("detail"))
    {
        if (!Command.HasTypedField<EJson::String>(TEXT("locationId")) ||
            !Command.TryGetStringField(TEXT("locationId"), Query.LocationId) || !ValidLocationId(Query.LocationId)) return {};
        return Base + TEXT("locations/") + Query.LocationId + TEXT("/inventory");
    }
    if (Query.Operation!=TEXT("page")) return {};

    Query.StateFilter.Reset();
    if (Command.HasField(TEXT("stateFilter")))
    {
        FString Filter;
        if (!Command.HasTypedField<EJson::String>(TEXT("stateFilter")) ||
            !Command.TryGetStringField(TEXT("stateFilter"),Filter)) return {};
        if (Filter==TEXT("occupied")) Query.StateFilter=EGHSInventoryState::Occupied;
        else if (Filter==TEXT("empty")) Query.StateFilter=EGHSInventoryState::Empty;
        else if (Filter==TEXT("unknown")) Query.StateFilter=EGHSInventoryState::Unknown;
        else if (Filter!=TEXT("all")) return {};
    }
    double Limit = 100;
    if (Command.HasField(TEXT("limit")) &&
        (!Command.HasTypedField<EJson::Number>(TEXT("limit")) || !Command.TryGetNumberField(TEXT("limit"), Limit) ||
         !FMath::IsFinite(Limit) || Limit < 1 || Limit > 500 || int32(Limit) != Limit)) return {};

    Query.Limit = int32(Limit);
    if (Command.HasField(TEXT("cursor")) &&
        (!Command.HasTypedField<EJson::String>(TEXT("cursor")) || !Command.TryGetStringField(TEXT("cursor"), Query.Cursor))) return {};
    FString Path = Base + FString::Printf(TEXT("locations?include_inventory=true&limit=%d"), Query.Limit);
    if (Command.HasField(TEXT("sourceMode")) &&
        (!Command.HasTypedField<EJson::String>(TEXT("sourceMode")) || !Command.TryGetStringField(TEXT("sourceMode"),Query.SourceMode) ||
         (Query.SourceMode!=TEXT("odps") && Query.SourceMode!=TEXT("adb")))) return {};
    if (Command.HasField(TEXT("sourcePartition")))
    {
        if (Query.SourceMode!=TEXT("odps") || !Command.HasTypedField<EJson::String>(TEXT("sourcePartition")) ||
            !Command.TryGetStringField(TEXT("sourcePartition"),Query.SourcePartition) || !ValidPartition(Query.SourcePartition)) return {};
        Path+=TEXT("&source_partition=")+Query.SourcePartition;
    }
    else if (Query.SourceMode==TEXT("odps")) return {};
    if (Query.Cursor == TEXT("0")) return Path;
    return ValidLocationId(Query.Cursor) ? Path + TEXT("&after_location_id=") + Query.Cursor : FString();
}

bool Identifier(const FString& Value, int32 Max=256, bool bAlnumFirst=true)
{
    const auto Alnum=[](TCHAR C){return (C>='a' && C<='z') || (C>='A' && C<='Z') || (C>='0' && C<='9');};
    if (Value.IsEmpty() || Value.Len()>Max || Value==TEXT(".") || Value==TEXT("..") || (bAlnumFirst && !Alnum(Value[0]))) return false;
    for (TCHAR C:Value)
        if (!Alnum(C) && C!='.' && C!='-' && C!='_' && C!=':') return false;
    return true;
}

bool TextField(const FJsonObject& Cmd, const TCHAR* Key, FString& Out, int32 MaxLength)
{
    return Cmd.HasTypedField<EJson::String>(Key) && Cmd.TryGetStringField(Key,Out) && !Out.IsEmpty() &&
        Out.Len()<=MaxLength && !Out.Contains(TEXT("\r")) && !Out.Contains(TEXT("\n"));
}

bool IntegerField(const FJsonObject& Cmd,const TCHAR* Key,int64 Min,int64 Max,int64& Out)
{
    double N=0;
    if (!Cmd.HasTypedField<EJson::Number>(Key) || !Cmd.TryGetNumberField(Key,N) || !FMath::IsFinite(N) ||
        N<Min || N>Max || double(int64(N))!=N) return false;
    Out=int64(N);
    return true;
}

bool TimeWindow(const FJsonObject& Cmd,int64& Start,int64& End)
{
    constexpr int64 MaxJs=9007199254740991LL;
    return IntegerField(Cmd,TEXT("startTsMs"),0,MaxJs,Start) && IntegerField(Cmd,TEXT("endTsMs"),0,MaxJs,End) && Start<End;
}

void Param(FString& Path,const TCHAR* Name,const FString& Value)
{
    Path+=Path.Contains(TEXT("?")) ? TEXT("&") : TEXT("?");
    Path+=Name;
    Path+=TEXT("=")+FGenericPlatformHttp::UrlEncode(Value);
}

bool AddFresh(const FJsonObject& Cmd,FString& Path)
{
    if (!Cmd.HasField(TEXT("requireFresh"))) return true;
    if (!Cmd.HasTypedField<EJson::Boolean>(TEXT("requireFresh"))) return false;
    Param(Path,TEXT("require_fresh"), Cmd.GetBoolField(TEXT("requireFresh")) ? TEXT("true") : TEXT("false"));
    return true;
}

bool PageParams(const FJsonObject& Cmd,FInventoryQuery& Query,FString& Path)
{
    int64 Limit=100;
    if (Cmd.HasField(TEXT("limit")) && !IntegerField(Cmd,TEXT("limit"),1,500,Limit)) return false;
    Query.Limit=int32(Limit);
    Param(Path,TEXT("limit"),FString::FromInt(Query.Limit));
    if (!Cmd.HasField(TEXT("cursor"))) return true;
    FString Cursor;
    if (!TextField(Cmd,TEXT("cursor"),Cursor,1024)) return false;
    Param(Path,TEXT("cursor"),Cursor);
    return true;
}

bool OrderWindow(const FJsonObject& Cmd,FString& Path)
{
    const TCHAR* Names[]={TEXT("operationStartAt"),TEXT("operationEndAt")};
    const TCHAR* Params[]={TEXT("operation_start_at"),TEXT("operation_end_at")};
    for (int32 I=0; I<2; ++I)
    {
        if (!Cmd.HasField(Names[I])) continue;
        FString Value;
        FDateTime Parsed;
        if (!TextField(Cmd,Names[I],Value,48) || !FDateTime::ParseIso8601(*Value,Parsed)) return false;
        Param(Path,Params[I],Value);
    }
    return true;
}

bool BusinessType(const FString& Type) { return Type==TEXT("picking") || Type==TEXT("sowing"); }

bool CreateJob(const FJsonObject& Cmd,FWarehouseJsonRequest& Request)
{
    int64 Start=0,End=0;
    FString Revision;
    const TArray<TSharedPtr<FJsonValue>>* Types=nullptr;
    if (!TimeWindow(Cmd,Start,End) || End-Start>86400000 || !TextField(Cmd,TEXT("sceneRevision"),Revision,256) ||
        !Identifier(Revision) || !TextField(Cmd,TEXT("idempotencyKey"),Request.IdempotencyKey,128) ||
        !Identifier(Request.IdempotencyKey,128) || !Cmd.TryGetArrayField(TEXT("businessTypes"),Types) || Types->IsEmpty() || Types->Num()>2) return false;
    TSet<FString> Seen;
    for (const auto& Value:*Types)
    {
        if (!Value || Value->Type!=EJson::String) return false;
        const FString Type=Value->AsString();
        if (!BusinessType(Type) || Seen.Contains(Type)) return false;
        Seen.Add(Type);
    }
    auto Body=MakeShared<FJsonObject>();
    Body->SetNumberField(TEXT("start_ts_ms"),double(Start));
    Body->SetNumberField(TEXT("end_ts_ms"),double(End));
    Body->SetArrayField(TEXT("business_types"),*Types);
    Body->SetStringField(TEXT("scene_revision"),Revision);
    for (const TCHAR* Optional:{TEXT("timezone"),TEXT("selection")})
    {
        if (!Cmd.HasField(Optional)) continue;
        FString Value;
        if (!TextField(Cmd,Optional,Value,128) || (FCString::Strcmp(Optional,TEXT("selection"))==0 && Value!=TEXT("activity_in_window"))) return false;
        Body->SetStringField(Optional,Value);
    }
    Request.bPost=true;
    return FJsonSerializer::Serialize(Body,TJsonWriterFactory<TCHAR,TCondensedJsonPrintPolicy<TCHAR>>::Create(&Request.Body));
}

FString DatasetPath(const FJsonObject& Cmd,FInventoryQuery& Q)
{
    static const TMap<FString,FString> Suffix={{TEXT("businessOrders"),TEXT("business-orders")},{TEXT("businessLocations"),TEXT("business-locations")},
        {TEXT("orderActions"),TEXT("order-actions")},{TEXT("manifest"),TEXT("manifest")},{TEXT("quality"),TEXT("quality")},{TEXT("chunk"),TEXT("chunks")}};
    const FString* Endpoint=Suffix.Find(Q.Operation);
    FString Path=TEXT("/v1/simulation-datasets");
    if (Q.Operation!=TEXT("datasets"))
    {
        if (!Endpoint || !TextField(Cmd,TEXT("datasetId"),Q.DatasetId,256) || !Identifier(Q.DatasetId)) return {};
        Path+=TEXT("/")+Q.DatasetId+TEXT("/")+*Endpoint;
        if (Q.Operation==TEXT("chunk"))
            return TextField(Cmd,TEXT("chunkId"),Q.ChunkId,256) && Identifier(Q.ChunkId) ? Path+TEXT("/")+Q.ChunkId : FString();
        if (Q.Operation==TEXT("manifest") || Q.Operation==TEXT("quality")) return Path;
    }
    else Param(Path,TEXT("warehouse_id"),Q.WarehouseId);
    if (!PageParams(Cmd,Q,Path)) return {};
    if (Q.Operation==TEXT("datasets") || Q.Operation==TEXT("orderActions"))
    {
        int64 Start=0,End=0;
        if (!TimeWindow(Cmd,Start,End)) return {};
        Param(Path,TEXT("start_ts_ms"),LexToString(Start));
        Param(Path,TEXT("end_ts_ms"),LexToString(End));
    }
    if (Q.Operation==TEXT("datasets")) return Path;
    if (!AddFresh(Cmd,Path)) return {};
    FString Type;
    if (Cmd.HasField(TEXT("businessType")))
    {
        if (Q.Operation==TEXT("businessLocations") || !TextField(Cmd,TEXT("businessType"),Type,7) || !BusinessType(Type)) return {};
        Param(Path,TEXT("business_type"),Type);
    }
    if (Q.Operation==TEXT("orderActions"))
    {
        if (Cmd.HasField(TEXT("bucketSeconds")))
        {
            int64 Bucket=0;
            if (!IntegerField(Cmd,TEXT("bucketSeconds"),300,3600,Bucket) || (Bucket!=300 && Bucket!=900 && Bucket!=1800 && Bucket!=3600)) return {};
            Param(Path,TEXT("bucket_seconds"),LexToString(Bucket));
        }
        if (Cmd.HasField(TEXT("orderId")))
        {
            FString Id;
            if (Type.IsEmpty() || !TextField(Cmd,TEXT("orderId"),Id,256)) return {};
            Param(Path,TEXT("order_id"),Id);
        }
    }
    return Path;
}

FString RelativePath(const FJsonObject& Cmd,FInventoryQuery& Q)
{
    if (!TextField(Cmd,TEXT("operation"),Q.Operation,32)) return {};
    const FString& Op=Q.Operation;
    const FString Base=TEXT("/v1/warehouses/") + Q.WarehouseId;
    FString Path;
    if (Op==TEXT("healthLive")) return TEXT("/health/live");
    if (Op==TEXT("healthReady")) return TEXT("/health/ready");
    if (Op==TEXT("summary") || Op==TEXT("page") || Op==TEXT("detail")) Path=InventoryPath(Cmd,Q);
    else if (Op==TEXT("warehouses")) Path=TEXT("/v1/warehouses");
    else if (Op==TEXT("warehouse")) Path=Base;
    else if (Op==TEXT("integrity")) Path=Base+TEXT("/data-integrity");
    else if (Op==TEXT("order") || Op==TEXT("orderLocations"))
    {
        if (!TextField(Cmd,TEXT("orderCode"),Q.OrderCode,80) || !Identifier(Q.OrderCode,80,false)) return {};
        Path=Base+TEXT("/picking-orders/")+Q.OrderCode;
        if (Op==TEXT("orderLocations")) Path+=TEXT("/locations");
        if (!OrderWindow(Cmd,Path)) return {};
        Q.Http.TimeoutSeconds=65.f;
    }
    else if (Op==TEXT("createJob"))
        return CreateJob(Cmd,Q.Http) ? Base+TEXT("/simulation-datasets") : FString();
    else if (Op==TEXT("job") || Op==TEXT("cancelJob"))
    {
        if (!TextField(Cmd,TEXT("jobId"),Q.JobId,256) || !Identifier(Q.JobId)) return {};
        Q.Http.bPost=Op==TEXT("cancelJob");
        return TEXT("/v1/simulation-dataset-jobs/")+Q.JobId+(Q.Http.bPost ? TEXT("/cancel") : TEXT(""));
    }
    else return DatasetPath(Cmd,Q);
    return !Path.IsEmpty() && AddFresh(Cmd,Path) ? Path : FString();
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

bool CachedLocationId(const FJsonObject& Command, FString& LocationId)
{
    return Command.HasTypedField<EJson::String>(TEXT("locationId")) &&
        Command.TryGetStringField(TEXT("locationId"),LocationId) && ValidLocationId(LocationId);
}

TSharedRef<FJsonObject> CachedLocationResponse(const FString& Id,
    const TSharedPtr<const FWarehouseLocationSnapshot>& Snapshot, const FString& WarehouseId, const FString& LocationId)
{
    if (!Snapshot || Snapshot->WarehouseId!=WarehouseId)
        return Envelope(Id,503,TEXT("inventory_snapshot_unavailable"));
    if (!Snapshot->FindById(LocationId))
        return Envelope(Id,404,TEXT("inventory_snapshot_location_missing"));
    const auto Data=Snapshot->Location(LocationId);
    return Data ? Envelope(Id,200,FString(),Data) : Envelope(Id,503,TEXT("inventory_snapshot_unavailable"));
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
    const FString& Op=Query.Operation;
    if (Op==TEXT("chunk"))
    {
        if (!Response.Json || Response.Json->Type!=EJson::Array) return Envelope(Id,Status,TEXT("invalid_chunk_response"));
        auto Result=Envelope(Id,Status,FString());
        Result->SetField(TEXT("data"),Response.Json);
        return Result;
    }
    if (!Data) return Envelope(Id,Status,TEXT("invalid_api_response"));
    auto IsString=[&Data](const TCHAR* Key,const FString& Expected)
    {
        FString Value;
        return Data->HasTypedField<EJson::String>(Key) && Data->TryGetStringField(Key,Value) && Value==Expected;
    };
    // Catalogs and job acknowledgements have different top-level scopes; quality has no warehouse identifier.
    const bool bScoped=Op!=TEXT("warehouses") && Op!=TEXT("datasets") && Op!=TEXT("quality") &&
        Op!=TEXT("cancelJob") && Op!=TEXT("createJob") && Op!=TEXT("healthLive") && Op!=TEXT("healthReady");
    if (bScoped && !IsString(TEXT("warehouse_id"),Query.WarehouseId)) return Envelope(Id,Status,TEXT("invalid_warehouse_response"));
    if (Op==TEXT("warehouses") && !Data->HasTypedField<EJson::Array>(TEXT("warehouses"))) return Envelope(Id,Status,TEXT("invalid_directory_response"));
    if (Op==TEXT("warehouse") && !Data->HasTypedField<EJson::Object>(TEXT("warehouse"))) return Envelope(Id,Status,TEXT("invalid_profile_response"));
    if (Op==TEXT("integrity") && !Data->HasTypedField<EJson::Object>(TEXT("counts"))) return Envelope(Id,Status,TEXT("invalid_integrity_response"));
    if ((Op==TEXT("healthLive") || Op==TEXT("healthReady")) && !Data->HasTypedField<EJson::String>(TEXT("status")))
        return Envelope(Id,Status,TEXT("invalid_health_response"));
    if (Op==TEXT("datasets"))
    {
        const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
        if (!Data->TryGetArrayField(TEXT("datasets"),Rows) || Rows->Num()>Query.Limit) return Envelope(Id,Status,TEXT("invalid_dataset_index"));
        for (const auto& Row:*Rows)
        {
            const TSharedPtr<FJsonObject>* Entry=nullptr;
            FString Warehouse,Dataset;
            if (!Row || !Row->TryGetObject(Entry) || !Entry || !Entry->IsValid() ||
                !(*Entry)->TryGetStringField(TEXT("warehouse_id"),Warehouse) || Warehouse!=Query.WarehouseId ||
                !(*Entry)->TryGetStringField(TEXT("dataset_id"),Dataset) || !Identifier(Dataset))
                return Envelope(Id,Status,TEXT("invalid_dataset_index"));
        }
    }
    if (Op==TEXT("job") || Op==TEXT("createJob") || Op==TEXT("cancelJob"))
    {
        FString Job;
        if (!Data->TryGetStringField(TEXT("job_id"),Job) || !Identifier(Job) || (!Query.JobId.IsEmpty() && Query.JobId!=Job) ||
            !Data->HasTypedField<EJson::String>(TEXT("state"))) return Envelope(Id,Status,TEXT("invalid_job_response"));
    }
    if ((Op==TEXT("order") || Op==TEXT("orderLocations")) && !IsString(TEXT("order_code"),Query.OrderCode))
        return Envelope(Id,Status,TEXT("invalid_order_response"));
    if (!Query.DatasetId.IsEmpty() && Op!=TEXT("quality") && !IsString(TEXT("dataset_id"),Query.DatasetId))
        return Envelope(Id,Status,TEXT("invalid_dataset_response"));
    if (Op==TEXT("manifest") && !Data->HasTypedField<EJson::Array>(TEXT("chunks"))) return Envelope(Id,Status,TEXT("invalid_manifest"));
    if (Op==TEXT("page"))
    {
        if (!Query.SourceMode.IsEmpty() && !IsString(TEXT("source_mode"),Query.SourceMode))
            return Envelope(Id,Status,TEXT("inventory_source_changed"));
        if (IsString(TEXT("source_mode"),TEXT("odps")))
        {
            FString Partition;
            if (!Data->HasTypedField<EJson::String>(TEXT("source_partition")) || !Data->TryGetStringField(TEXT("source_partition"),Partition) ||
                !ValidPartition(Partition) || (Query.Cursor!=TEXT("0") && Query.SourcePartition.IsEmpty()) ||
                (!Query.SourcePartition.IsEmpty() && Query.SourcePartition!=Partition))
                return Envelope(Id,Status,TEXT("inventory_source_changed"));
        }
        if (!MatchesPage(Query,*Data)) return Envelope(Id,Status,TEXT("invalid_locations_response"));
    }
    if (Op==TEXT("summary") || Op==TEXT("detail"))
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

FGHSInventoryApi::FGHSInventoryApi(FOnResponse InOnResponse, FString InWarehouseId, FApplySnapshot InApply)
    : WarehouseId(MoveTemp(InWarehouseId)), Origin(TEXT("https://pro-22122.iyunquna.com")), ApplySnapshot(MoveTemp(InApply)), OnResponse(MoveTemp(InOnResponse)), Http(MakeShared<FWarehouseJsonHttpClient>())
{
    FString Configured;
    if (GConfig && GConfig->GetString(TEXT("GHS.Inventory"), TEXT("BaseUrl"), Configured, GGameIni))
    {
        Origin = Configured.TrimStartAndEnd();
        Origin.RemoveFromEnd(TEXT("/"));
    }
    GatewayBearerToken=FPlatformMisc::GetEnvironmentVariable(TEXT("GHS_GATEWAY_BEARER_TOKEN"));
    SnapshotDirectory=FPaths::ProjectSavedDir()/TEXT("WarehouseInventory/v1")/
        FMD5::HashAnsiString(*(Origin+TEXT("|")+GatewayBearerToken))/WarehouseId;
}

FGHSInventoryApi::~FGHSInventoryApi()
{
    if (SnapshotRequest) SnapshotRequest->CancelRequest();
}

void FGHSInventoryApi::FinishSync(int32 Status, const FString& Error, int32 Mapped, double RetryAfter, bool FromCache)
{
    TSharedPtr<FJsonObject> Data;
    if (Error.IsEmpty() && Snapshot)
    {
        Data = MakeShared<FJsonObject>();
        Data->SetStringField(TEXT("warehouse_id"), WarehouseId);
        Data->SetNumberField(TEXT("row_count"), Snapshot->Locations.Num());
        Data->SetNumberField(TEXT("mapped_count"), Mapped);
        Data->SetBoolField(TEXT("from_cache"),FromCache);
        UE_LOG(LogTemp, Display, TEXT("WAREHOUSE_LOCATION_SYNC warehouse=%s rows=%d mapped=%d"), *WarehouseId, Snapshot->Locations.Num(), Mapped);
    }
    else UE_LOG(LogTemp, Warning, TEXT("WAREHOUSE_LOCATION_SYNC warehouse=%s status=%d error=%s"), *WarehouseId, Status, *Error);
    const auto Waiters = MoveTemp(SyncWaiters);
    for (const FString& RequestId : Waiters)
        OnResponse(TEXT("sceneSync"), Envelope(RequestId, Status, Error, Data, RetryAfter));
}

void FGHSInventoryApi::EnsureSnapshot(bool Refresh, FOnSnapshot Callback)
{
    if (Snapshot && !Refresh)
    {
        Callback({Snapshot,FString(),200},true);
        return;
    }
    RefreshRequested|=Refresh;
    SnapshotWaiters.Add(MoveTemp(Callback));
    if (SnapshotWaiters.Num()>1) return;
    if (Refresh)
    {
        FetchSnapshot();
        return;
    }
    ReadCachedSnapshot([Weak=AsWeak()](const FWarehouseLocationSnapshotResult& Cached,bool)
    {
        if (const auto Self=Weak.Pin())
        {
            if (Cached.Snapshot && Self->RefreshRequested)
            {
                Self->Snapshot=Cached.Snapshot;
                Self->CachedLocationSnapshot.Reset();
                Self->FetchSnapshot();
            }
            else if (Cached.Snapshot) Self->SnapshotReady(Cached,true);
            else Self->FetchSnapshot();
        }
    });
}

void FGHSInventoryApi::ReadCachedSnapshot(FOnSnapshot Callback)
{
    const auto Available=Snapshot ? Snapshot : CachedLocationSnapshot;
    if (Available)
    {
        Callback({Available,FString(),200},true);
        return;
    }
    CacheReadWaiters.Add(MoveTemp(Callback));
    if (CacheReadWaiters.Num()>1) return;
    // The cold scene load, pagination and rapid detail selections share one
    // parser/index allocation, even for warehouses with hundreds of thousands of rows.
    Async(EAsyncExecution::ThreadPool,[Weak=AsWeak(),Directory=SnapshotDirectory,Warehouse=WarehouseId]
    {
        auto Cached=WarehouseLocationSnapshot::LoadCached(Directory,Warehouse);
        AsyncTask(ENamedThreads::GameThread,[Weak,Cached=MoveTemp(Cached)]() mutable
        {
            if (const auto Self=Weak.Pin())
            {
                // A refreshed snapshot may have arrived while disk parsing was in flight.
                if (Self->Snapshot) Cached={Self->Snapshot,FString(),200};
                else Self->CachedLocationSnapshot=Cached.Snapshot;
                const auto Waiters=MoveTemp(Self->CacheReadWaiters);
                for (const auto& Waiter:Waiters) Waiter(Cached,true);
            }
        });
    });
}

void FGHSInventoryApi::FetchSnapshot()
{
    SnapshotRequest=WarehouseLocationSnapshot::Fetch(Origin,WarehouseId,GatewayBearerToken,
        [Weak=AsWeak()](FWarehouseLocationSnapshotResult Result)
        {
            if (const auto Self=Weak.Pin()) Self->SnapshotReady(MoveTemp(Result),false);
        },SnapshotDirectory);
}

void FGHSInventoryApi::SnapshotReady(FWarehouseLocationSnapshotResult Result, bool FromCache)
{
    SnapshotRequest.Reset();
    RefreshRequested=false;
    if (Snapshot && Result.Snapshot)
    {
        FDateTime Previous,Next;
        if (FDateTime::ParseIso8601(*Snapshot->SourceReadAtUtc,Previous) &&
            FDateTime::ParseIso8601(*Result.Snapshot->SourceReadAtUtc,Next) && Next<Previous)
        {
            Result.Snapshot.Reset();
            Result.Error=TEXT("inventory_source_older_than_cache");
        }
    }
    if (Result.Snapshot)
    {
        Snapshot=Result.Snapshot;
        CachedLocationSnapshot.Reset();
    }
    const auto Waiters=MoveTemp(SnapshotWaiters);
    for (const auto& Callback : Waiters) Callback(Result,FromCache);
}

void FGHSInventoryApi::Sync(const FString& Id, bool Refresh)
{
    const bool bRunning = !SyncWaiters.IsEmpty();
    SyncWaiters.AddUnique(Id);
    if (bRunning) return;
    EnsureSnapshot(Refresh,[Weak = AsWeak()](const FWarehouseLocationSnapshotResult& Result,bool FromCache)
    {
        const auto Self = Weak.Pin();
        if (!Self) return;
        if (!Result.Snapshot)
        {
            Self->FinishSync(Result.Status, Result.Error, 0, Result.RetryAfterSeconds);
            return;
        }
        if (Result.Snapshot==Self->AppliedSnapshot.Pin())
        {
            Self->FinishSync(200,FString(),Self->AppliedMappedCount,0,FromCache);
            return;
        }
        auto Complete = [Weak, Next = Result.Snapshot,FromCache](int32 Mapped)
        {
            if (const auto Api = Weak.Pin())
            {
                if (Mapped == INDEX_NONE)
                {
                    Api->FinishSync(503, TEXT("scene_inventory_not_applied"));
                    return;
                }
                Api->AppliedSnapshot=Next;
                Api->AppliedMappedCount=Mapped;
                Api->FinishSync(200, FString(), Mapped,0,FromCache);
            }
        };
        if (!Self->ApplySnapshot || !Self->ApplySnapshot(Result.Snapshot, Complete))
        {
            Self->FinishSync(503, TEXT("scene_inventory_not_applied"));
        }
    });
}

namespace
{
template<class TVisit>
TSharedRef<FJsonObject> RankLocations(const FString& WarehouseId, const FString& Query, TVisit Visit)
{
    struct FMatch { int32 Rank; const FString* Code; const FString* Id; };
    auto Better=[](const FMatch& A,const FMatch& B)
    {
        if (A.Rank!=B.Rank) return A.Rank<B.Rank;
        const int32 Order=A.Code->Compare(*B.Code);
        return Order ? Order<0 : *A.Id<*B.Id;
    };
    TArray<FMatch,TInlineAllocator<10>> Best;
    Visit([&](const FString& Id, const FString& Code)
    {
        const bool bExact=Id==Query || Code.Equals(Query,ESearchCase::IgnoreCase);
        const int32 Pos=bExact ? 0 : Code.Find(Query,ESearchCase::IgnoreCase);
        if (Pos==INDEX_NONE) return;
        FMatch Match{bExact?0:Pos==0?1:2,&Code,&Id};
        if (Best.Num()==10)
        {
            if (!Better(Match,Best.Last())) return;
            Best.Pop(EAllowShrinking::No);
        }
        int32 At=Best.Num();
        while (At>0 && Better(Match,Best[At-1])) --At;
        Best.Insert(Match,At);
    });
    TArray<TSharedPtr<FJsonValue>> Rows;
    for (const auto& Match:Best)
    {
        auto Row=MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("location_id"),*Match.Id);
        Row->SetStringField(TEXT("location_code"),*Match.Code);
        Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    auto Result=MakeShared<FJsonObject>();
    Result->SetStringField(TEXT("warehouse_id"),WarehouseId);
    Result->SetArrayField(TEXT("locations"),MoveTemp(Rows));
    return Result;
}

}
void FGHSInventoryApi::Search(const FString& Id, const FString& Query)
{
    Async(EAsyncExecution::ThreadPool, [Weak = AsWeak(), Data = Snapshot, Query, Id]()
    {
        auto Matches = RankLocations(Data->WarehouseId, Query, [&Data](auto Visit)
        {
            for (const auto& Row : Data->Locations) Visit(Row.Id, Row.Code);
        });
        AsyncTask(ENamedThreads::GameThread, [Weak, Matches, Id]()
        {
            if (const auto Self = Weak.Pin())
                Self->OnResponse(TEXT("lookupLocations"), Envelope(Id, 200, FString(), Matches));
        });
    });
}

void FGHSInventoryApi::Request(const FJsonObject& Command)
{
    FString Id;
    if (!Command.HasTypedField<EJson::String>(TEXT("requestId")) ||
        !Command.TryGetStringField(TEXT("requestId"), Id) || Id.IsEmpty() || Id.Len() > 128) return;
    FInventoryQuery Query;
    FString Operation;
    Command.TryGetStringField(TEXT("operation"),Operation);
    Query.WarehouseId=WarehouseId;
    FString RequestedWarehouse;
    if ((WarehouseId!=TEXT("108") && WarehouseId!=TEXT("66")) ||
        (Command.HasField(TEXT("warehouseId")) &&
        (!Command.HasTypedField<EJson::String>(TEXT("warehouseId")) || !Command.TryGetStringField(TEXT("warehouseId"),RequestedWarehouse) || RequestedWarehouse!=WarehouseId)))
    {
        OnResponse(Operation,Envelope(Id,400,TEXT("invalid_warehouse_request")));
        return;
    }
    if (Operation==TEXT("sceneSync"))
    {
        bool Refresh=false;
        Command.TryGetBoolField(TEXT("refresh"),Refresh);
        Sync(Id,Refresh);
        return;
    }
    if (Operation==TEXT("lookupLocations"))
    {
        FString Search;
        const bool bText=TextField(Command,TEXT("query"),Search,256);
        Search.TrimStartAndEndInline();
        if (!bText || Search.IsEmpty())
            OnResponse(Operation,Envelope(Id,400,TEXT("invalid_query")));
        else EnsureSnapshot(false,[this,Id,Search](const FWarehouseLocationSnapshotResult& Result,bool)
        {
            if (Result.Snapshot) this->Search(Id,Search);
            else OnResponse(TEXT("lookupLocations"),Envelope(Id,Result.Status,Result.Error));
        });
        return;
    }
    if (Operation==TEXT("locationSnapshot"))
    {
        FString LocationId;
        if (!CachedLocationId(Command,LocationId))
        {
            OnResponse(Operation,Envelope(Id,400,TEXT("invalid_location_id")));
            return;
        }
        // This is only a preview of already cached fields. It must never start a
        // full-warehouse request or wait behind the separate SKU detail request.
        ReadCachedSnapshot([Weak=AsWeak(),Warehouse=WarehouseId,Id,LocationId](const FWarehouseLocationSnapshotResult& Cached,bool)
        {
            Async(EAsyncExecution::ThreadPool,[Weak,Data=Cached.Snapshot,Warehouse,Id,LocationId]
            {
                auto Result=CachedLocationResponse(Id,Data,Warehouse,LocationId);
                AsyncTask(ENamedThreads::GameThread,[Weak,Result]
                {
                    if (const auto Self=Weak.Pin()) Self->OnResponse(TEXT("locationSnapshot"),Result);
                });
            });
        });
        return;
    }
    const FString Path = RelativePath(Command, Query);
    if (Path.IsEmpty())
    {
        OnResponse(Query.Operation, Envelope(Id, 400, TEXT("invalid_request")));
        return;
    }
    if (Operation==TEXT("page"))
    {
        EnsureSnapshot(false,[this,Weak=AsWeak(),Id,Query](const FWarehouseLocationSnapshotResult& Result,bool)
        {
            if (!Result.Snapshot)
            {
                OnResponse(TEXT("page"),Envelope(Id,Result.Status,Result.Error,nullptr,Result.RetryAfterSeconds));
                return;
            }
            Async(EAsyncExecution::ThreadPool,[Weak,Data=Result.Snapshot,Id,Query]
            {
                FWarehouseJsonHttpResult Response;
                Response.Status=200;
                Response.Data=Data->Page(Query.Cursor,Query.Limit,Query.StateFilter);
                auto ResultEnvelope=ReadResponse(Id,Query,Response);
                AsyncTask(ENamedThreads::GameThread,[Weak,Id,ResultEnvelope]
                {
                    if (const auto Self=Weak.Pin()) Self->OnResponse(TEXT("page"),ResultEnvelope);
                });
            });
        });
        return;
    }
    if ((Query.Operation==TEXT("quality") && !ManifestChunks.Contains(Query.DatasetId)) ||
        (Query.Operation==TEXT("chunk") && (!ManifestChunks.Contains(Query.DatasetId) || !ManifestChunks[Query.DatasetId].Contains(Query.ChunkId))) ||
        (Query.Operation==TEXT("cancelJob") && !WarehouseJobs.Contains(Query.JobId)))
    {
        OnResponse(Query.Operation,Envelope(Id,400,TEXT("unverified_resource")));
        return;
    }
    FWarehouseJsonRequest RequestOptions=MoveTemp(Query.Http);
    RequestOptions.Url=Origin+Path;
    if (Query.Operation!=TEXT("healthLive") && Query.Operation!=TEXT("healthReady")) RequestOptions.BearerToken=GatewayBearerToken;
    Http->Send(Id, RequestOptions, [Weak = AsWeak(), Id, Query](FWarehouseJsonHttpResult Response)
    {
        if (const auto Self = Weak.Pin())
        {
            auto Result=ReadResponse(Id,Query,Response);
            if (!Response.ETag.IsEmpty()) Result->SetStringField(TEXT("etag"),Response.ETag);
            if (Result->GetBoolField(TEXT("ok")))
            {
                if (Query.Operation==TEXT("createJob") || Query.Operation==TEXT("job"))
                {
                    const FString Job=Response.Data->GetStringField(TEXT("job_id"));
                    if (Self->WarehouseJobs.Num()>=256 && !Self->WarehouseJobs.Contains(Job))
                        Self->WarehouseJobs.Remove(*Self->WarehouseJobs.CreateConstIterator());
                    Self->WarehouseJobs.Add(Job);
                }
                if (Query.Operation==TEXT("manifest"))
                {
                    TSet<FString> ChunkIds;
                    for (const auto& Value:Response.Data->GetArrayField(TEXT("chunks")))
                    {
                        const TSharedPtr<FJsonObject>* Chunk=nullptr;
                        FString ChunkId;
                        if (!Value || !Value->TryGetObject(Chunk) || !Chunk || !Chunk->IsValid() ||
                            !(*Chunk)->TryGetStringField(TEXT("chunk_id"),ChunkId) || !Identifier(ChunkId) || ChunkIds.Contains(ChunkId))
                        {
                            Self->OnResponse(Query.Operation,Envelope(Id,Response.Status,TEXT("invalid_manifest")));
                            return;
                        }
                        ChunkIds.Add(ChunkId);
                    }
                    if (Self->ManifestChunks.Num()>=16 && !Self->ManifestChunks.Contains(Query.DatasetId))
                        Self->ManifestChunks.Remove(Self->ManifestChunks.CreateConstIterator().Key());
                    Self->ManifestChunks.Add(Query.DatasetId,MoveTemp(ChunkIds));
                }
            }
            Self->OnResponse(Query.Operation,Result);
        }
    });
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSInventoryCacheCoalescingTest, "GHS.Inventory.Live.CacheOnlyCoalescing",
    GHSAutomationTests::ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FGHSInventoryCacheCoalescingTest::RunTest(const FString&)
{
    const auto Api=MakeShared<FGHSInventoryApi>([](const FString&,const TSharedRef<FJsonObject>&){ });
    // No file or network is required: install a newly arrived in-memory snapshot
    // before the queued cache-miss completion returns to the game thread.
    Api->SnapshotDirectory=FPaths::ProjectSavedDir()/TEXT("Automation/MissingInventoryCache")/FGuid::NewGuid().ToString();
    const auto Fresh=MakeShared<FWarehouseLocationSnapshot>();
    Fresh->WarehouseId=TEXT("108");
    Fresh->SourceReadAtUtc=TEXT("2026-12-07T12:00:00Z");
    const auto Completed=MakeShared<int32>(0);
    for (int32 I=0; I<4; ++I)
        Api->ReadCachedSnapshot([this,Completed,Fresh](const FWarehouseLocationSnapshotResult& Result,bool FromCache)
        {
            TestTrue(TEXT("All cache waiters use the fresh snapshot arriving during disk work"),Result.Snapshot==Fresh);
            TestTrue(TEXT("Cache-only waiters retain a successful cache result"),FromCache && Result.Status==200 && Result.Error.IsEmpty());
            ++*Completed;
        });
    TestEqual(TEXT("Rapid selections join one in-flight disk reader"),Api->CacheReadWaiters.Num(),4);
    Api->Snapshot=Fresh;
    const double Deadline=FPlatformTime::Seconds()+10;
    AddCommand(new FFunctionLatentCommand([this,Api,Fresh,Completed,Deadline]
    {
        if (*Completed!=4 && FPlatformTime::Seconds()<Deadline) return false;
        TestEqual(TEXT("Every joined cache request completes"),*Completed,4);
        TestTrue(TEXT("Finished cache requests release their waiters"),Api->CacheReadWaiters.IsEmpty());
        TestFalse(TEXT("A late disk result does not retain or replace a fresh snapshot"),Api->CachedLocationSnapshot.IsValid());
        TestTrue(TEXT("Main snapshot survives cache fallback completion"),Api->Snapshot==Fresh);
        return true;
    }));
    return true;
}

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
    TestFalse(TEXT("Missing state filter retains all locations"),Query.StateFilter.IsSet());
    for (const auto& Pair:TMap<FString,EGHSInventoryState>{{TEXT("occupied"),EGHSInventoryState::Occupied},
        {TEXT("empty"),EGHSInventoryState::Empty},{TEXT("unknown"),EGHSInventoryState::Unknown}})
    {
        Command.SetStringField(TEXT("stateFilter"),Pair.Key);
        TestEqual(TEXT("State filter is handled locally, not invented in the upstream route"),RelativePath(Command,Query),
            FString(TEXT("/v1/warehouses/108/locations?include_inventory=true&limit=20")));
        TestTrue(TEXT("Selected stock state reaches the snapshot reader"),Query.StateFilter.IsSet() && Query.StateFilter.GetValue()==Pair.Value);
    }
    Command.SetStringField(TEXT("stateFilter"),TEXT("all"));
    TestFalse(TEXT("Explicit all clears a prior filter"),RelativePath(Command,Query).IsEmpty() || Query.StateFilter.IsSet());
    Command.SetStringField(TEXT("stateFilter"),TEXT("unsupported"));
    TestTrue(TEXT("Unsupported filter rejected"),RelativePath(Command,Query).IsEmpty());
    Command.SetNumberField(TEXT("stateFilter"),1);
    TestTrue(TEXT("Non-string filter rejected"),RelativePath(Command,Query).IsEmpty());
    Command.RemoveField(TEXT("stateFilter"));
    Command.SetStringField(TEXT("cursor"), TEXT("9007199254740993"));
    TestTrue(TEXT("Cursor retains integer precision"), RelativePath(Command, Query).EndsWith(TEXT("&after_location_id=9007199254740993")));
    Command.SetNumberField(TEXT("limit"), -1);
    TestTrue(TEXT("Unbounded query rejected"), RelativePath(Command, Query).IsEmpty());
    Command.SetStringField(TEXT("operation"), TEXT("detail"));
    Command.SetStringField(TEXT("locationId"), TEXT("1/other"));
    TestTrue(TEXT("Only location identifiers are accepted"), RelativePath(Command, Query).IsEmpty());
    Command.SetStringField(TEXT("locationId"), TEXT("3862165"));
    TestEqual(TEXT("Detail targets warehouse 108"), RelativePath(Command, Query), FString(TEXT("/v1/warehouses/108/locations/3862165/inventory")));
    FInventoryQuery MprQuery;
    MprQuery.WarehouseId=TEXT("66");
    TestEqual(TEXT("MPR detail uses its own warehouse endpoint"), RelativePath(Command,MprQuery),
        FString(TEXT("/v1/warehouses/66/locations/3862165/inventory")));
    FWarehouseJsonHttpResult OtherWarehouse;
    OtherWarehouse.Status=200;
    OtherWarehouse.Data=WarehouseJson::ParseObject(TEXT("{\"warehouse_id\":\"108\",\"inventory\":{\"location_id\":\"3862165\"}}"));
    TestFalse(TEXT("MPR detail rejects a matching location ID from GHS"),
        ReadResponse(TEXT("test"),MprQuery,OtherWarehouse)->GetBoolField(TEXT("ok")));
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
    Command.SetStringField(TEXT("operation"), TEXT("scenePage"));
    TestTrue(TEXT("Retired scene page has no route"), RelativePath(Command, Query).IsEmpty());
    Command.SetStringField(TEXT("operation"),TEXT("locationSnapshot"));
    Command.SetStringField(TEXT("locationId"),TEXT("9007199254740993"));
    FString CachedId;
    TestTrue(TEXT("Cache-only location accepts the exact large ID"),CachedLocationId(Command,CachedId));
    TestEqual(TEXT("Cache-only location never rounds IDs"),CachedId,FString(TEXT("9007199254740993")));
    TestTrue(TEXT("Cache-only location cannot fall through to an HTTP route"),RelativePath(Command,Query).IsEmpty());
    for (const TCHAR* Invalid:{TEXT("0"),TEXT("01"),TEXT("1/other"),TEXT("9223372036854775808")})
    {
        Command.SetStringField(TEXT("locationId"),Invalid);
        TestFalse(TEXT("Cache-only location rejects invalid IDs"),CachedLocationId(Command,CachedId));
    }
    Command.SetNumberField(TEXT("locationId"),4078851);
    TestFalse(TEXT("Cache-only location requires a string ID"),CachedLocationId(Command,CachedId));
    const auto CacheMiss=CachedLocationResponse(TEXT("cached"),nullptr,TEXT("108"),TEXT("4078851"));
    TestEqual(TEXT("Cache miss is unavailable, never an empty stock record"),CacheMiss->GetNumberField(TEXT("status")),503.0);
    TestEqual(TEXT("Cache miss is explicit"),CacheMiss->GetStringField(TEXT("error")),FString(TEXT("inventory_snapshot_unavailable")));
    TestTrue(TEXT("Cache miss has no fabricated data"),CacheMiss->HasTypedField<EJson::Null>(TEXT("data")));
    const auto EmptySnapshot=MakeShared<FWarehouseLocationSnapshot>();
    EmptySnapshot->WarehouseId=TEXT("108");
    const auto MissingLocation=CachedLocationResponse(TEXT("cached"),EmptySnapshot,TEXT("108"),TEXT("4078851"));
    TestEqual(TEXT("Missing cached location is distinct from an unavailable cache"),MissingLocation->GetNumberField(TEXT("status")),404.0);
    TestEqual(TEXT("Missing cached location has an explicit error"),MissingLocation->GetStringField(TEXT("error")),FString(TEXT("inventory_snapshot_location_missing")));
    TestFalse(TEXT("Foreign cached warehouse cannot supply location fields"),
        CachedLocationResponse(TEXT("cached"),EmptySnapshot,TEXT("66"),TEXT("4078851"))->GetBoolField(TEXT("ok")));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSBusinessApiTest, "GHS.Inventory.Live.BusinessProtocol",
    GHSAutomationTests::ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FGHSBusinessApiTest::RunTest(const FString&)
{
    const auto Route=[](const TCHAR* Operation,const FJsonObject& Params)
    {
        FJsonObject Cmd=Params;
        Cmd.SetStringField(TEXT("operation"),Operation);
        FInventoryQuery Query;
        FString Path=RelativePath(Cmd,Query);
        return TPair<FString,FInventoryQuery>(MoveTemp(Path),MoveTemp(Query));
    };
    FJsonObject Params;

    for (const auto& Pair:TMap<FString,FString>{{TEXT("healthLive"),TEXT("/health/live")},{TEXT("healthReady"),TEXT("/health/ready")},
        {TEXT("warehouses"),TEXT("/v1/warehouses")},{TEXT("warehouse"),TEXT("/v1/warehouses/108")},
        {TEXT("integrity"),TEXT("/v1/warehouses/108/data-integrity")}})
        TestEqual(*Pair.Key,Route(*Pair.Key,Params).Key,Pair.Value);
    Params.SetStringField(TEXT("orderCode"),TEXT(".."));
    TestTrue(TEXT("Reject dot segment"),Route(TEXT("order"),Params).Key.IsEmpty());
    Params.SetStringField(TEXT("orderCode"),TEXT("PK-001"));
    Params.SetBoolField(TEXT("requireFresh"),true);
    TestTrue(TEXT("Order identity and freshness"),Route(TEXT("orderLocations"),Params).Key.EndsWith(TEXT("/PK-001/locations?require_fresh=true")));
    Params.SetNumberField(TEXT("startTsMs"),100);
    Params.SetNumberField(TEXT("endTsMs"),500);
    Params.SetStringField(TEXT("datasetId"),TEXT("ds-1"));
    Params.SetStringField(TEXT("cursor"),TEXT("a+b=&c"));
    TestTrue(TEXT("Opaque cursor percent encoded"),Route(TEXT("datasets"),Params).Key.Contains(TEXT("cursor=a%2Bb%3D%26c"),ESearchCase::IgnoreCase));
    Params.SetStringField(TEXT("orderId"),TEXT("1"));
    TestTrue(TEXT("Action order ID requires business type"),Route(TEXT("orderActions"),Params).Key.IsEmpty());
    Params.SetStringField(TEXT("businessType"),TEXT("picking"));
    TestTrue(TEXT("Action includes explicit window"),Route(TEXT("orderActions"),Params).Key.Contains(TEXT("start_ts_ms=100")));
    TestTrue(TEXT("Business view path"),Route(TEXT("businessOrders"),Params).Key.Contains(TEXT("/ds-1/business-orders?")));
    Params.RemoveField(TEXT("businessType"));
    TestTrue(TEXT("Location view path"),Route(TEXT("businessLocations"),Params).Key.Contains(TEXT("/ds-1/business-locations?")));
    Params.SetStringField(TEXT("chunkId"),TEXT("events-0002"));
    TestEqual(TEXT("Chunk path"),Route(TEXT("chunk"),Params).Key,FString(TEXT("/v1/simulation-datasets/ds-1/chunks/events-0002")));
    Params.SetStringField(TEXT("chunkId"),TEXT("../private"));
    TestTrue(TEXT("Object storage path rejected"),Route(TEXT("chunk"),Params).Key.IsEmpty());
    Params.SetStringField(TEXT("jobId"),TEXT("job-123"));
    TestTrue(TEXT("Job status is GET"),!Route(TEXT("job"),Params).Value.Http.bPost);
    TestTrue(TEXT("Cancel job is explicit POST"),Route(TEXT("cancelJob"),Params).Value.Http.bPost);
    Params.SetStringField(TEXT("sceneRevision"),TEXT("ghs-2.4"));
    Params.SetArrayField(TEXT("businessTypes"),{MakeShared<FJsonValueString>(TEXT("picking"))});
    TestTrue(TEXT("Creation requires idempotency key"),Route(TEXT("createJob"),Params).Key.IsEmpty());
    Params.SetStringField(TEXT("idempotencyKey"),TEXT("audit-test"));
    const auto Create=Route(TEXT("createJob"),Params);
    TestTrue(TEXT("Explicit POST body and idempotency key"),Create.Value.Http.bPost && Create.Value.Http.Body.Contains(TEXT("\"scene_revision\":\"ghs-2.4\""))
        && Create.Value.Http.IdempotencyKey==TEXT("audit-test"));
    Params.SetNumberField(TEXT("endTsMs"),100+86400001);
    TestTrue(TEXT("Create window limited to 24 hours"),Route(TEXT("createJob"),Params).Key.IsEmpty());
    FWarehouseJsonHttpResult Wire;
    Wire.Status=200;
    Wire.Data=WarehouseJson::ParseObject(TEXT("{\"warehouse_id\":\"107\",\"job_id\":\"job-123\",\"state\":\"running\"}"));
    TestFalse(TEXT("Foreign job never accepted"),ReadResponse(TEXT("qa"),Route(TEXT("job"),Params).Value,Wire)->GetBoolField(TEXT("ok")));
    const TMap<FString,FString> TestLocations={{TEXT("999999999"),TEXT("CODE-TEST-X")},{TEXT("999999998"),TEXT("CODE-TEST")}};
    const auto Lookup=RankLocations(TEXT("108"),TEXT("code-test"),[&](auto Visit)
    {
        for (const auto& Pair : TestLocations) Visit(Pair.Key,Pair.Value);
    });
    const auto& Rows=Lookup->GetArrayField(TEXT("locations"));
    if (!TestEqual(TEXT("Prefix includes both identities"),Rows.Num(),2)) return false;
    TestEqual(TEXT("Exact case-insensitive code ranks first"),Rows[0]->AsObject()->GetStringField(TEXT("location_id")),FString(TEXT("999999998")));
    return true;
}
#endif
