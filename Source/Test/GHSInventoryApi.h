#pragma once

#include "CoreMinimal.h"

#include "Interfaces/IHttpRequest.h"

class FJsonObject;
struct FWarehouseLocationSnapshot;
struct FWarehouseLocationSnapshotResult;
class FWarehouseJsonHttpClient;

/** Routes GHS business requests from the embedded panel through the deployment gateway. */
class FGHSInventoryApi : public TSharedFromThis<FGHSInventoryApi>
{
public:
    using FOnResponse = TFunction<void(const FString& Operation, const TSharedRef<FJsonObject>& Envelope)>;

    using FApplySnapshot = TFunction<bool(TSharedPtr<const FWarehouseLocationSnapshot>, TFunction<void(int32)>)>;
    ~FGHSInventoryApi();
    explicit FGHSInventoryApi(FOnResponse InOnResponse, FString InWarehouseId = TEXT("108"), FApplySnapshot InApply = {});
    void Request(const FJsonObject& Command);

private:
#if WITH_DEV_AUTOMATION_TESTS
    friend class FGHSInventoryCacheCoalescingTest;
#endif
    const FString WarehouseId;
    FString Origin;
    FString GatewayBearerToken;
    FString SnapshotDirectory;
    TSet<FString> WarehouseJobs;
    TMap<FString,TSet<FString>> ManifestChunks;
    TSharedPtr<const FWarehouseLocationSnapshot> Snapshot;
    FApplySnapshot ApplySnapshot;
    FHttpRequestPtr SnapshotRequest;
    using FOnSnapshot = TFunction<void(const FWarehouseLocationSnapshotResult&, bool)>;
    TArray<FOnSnapshot> SnapshotWaiters;
    TArray<FOnSnapshot> CacheReadWaiters;
    TSharedPtr<const FWarehouseLocationSnapshot> CachedLocationSnapshot;
    bool RefreshRequested=false;
    TWeakPtr<const FWarehouseLocationSnapshot> AppliedSnapshot;
    int32 AppliedMappedCount = 0;
    TArray<FString> SyncWaiters;
    void EnsureSnapshot(bool Refresh, FOnSnapshot Callback);
    void ReadCachedSnapshot(FOnSnapshot Callback);
    void FetchSnapshot();
    void SnapshotReady(FWarehouseLocationSnapshotResult Result, bool FromCache);
    void Sync(const FString& Id, bool Refresh);
    void FinishSync(int32 Status, const FString& Error, int32 Mapped = 0, double RetryAfter = 0, bool FromCache = false);
    void Search(const FString& Id, const FString& Query);
    FOnResponse OnResponse;
    TSharedRef<FWarehouseJsonHttpClient> Http;
};
