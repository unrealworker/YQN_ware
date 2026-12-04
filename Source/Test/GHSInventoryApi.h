#pragma once

#include "CoreMinimal.h"

#include "Interfaces/IHttpRequest.h"

class FJsonObject;
struct FWarehouseLocationSnapshot;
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
    void RememberLocations(const FString& Operation,const FJsonObject& Data);

private:
    const FString WarehouseId;
    FString Origin;
    FString GatewayBearerToken;
    TSet<FString> WarehouseJobs;
    TMap<FString,TSet<FString>> ManifestChunks;
    struct FCode { FString Text; FDateTime ReadAt; };
    TMap<FString,FCode> LocationCodes;
    TSharedPtr<const FWarehouseLocationSnapshot> Snapshot;
    FApplySnapshot ApplySnapshot;
    FHttpRequestPtr SnapshotRequest;
    TArray<FString> SyncWaiters;
    void Sync(const FString& Id);
    void FinishSync(int32 Status, const FString& Error, int32 Mapped = 0, double RetryAfter = 0);
    void Search(const FString& Id, const FString& Query);
    TSharedRef<FJsonObject> LookupLocations(const FString& Query) const;
    FOnResponse OnResponse;
    TSharedRef<FWarehouseJsonHttpClient> Http;
};
