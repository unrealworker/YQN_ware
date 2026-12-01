#pragma once

#include "CoreMinimal.h"

class FJsonObject;
class FWarehouseJsonHttpClient;

/** Routes GHS business requests from the embedded panel through the deployment gateway. */
class FGHSInventoryApi : public TSharedFromThis<FGHSInventoryApi>
{
public:
    using FOnResponse = TFunction<void(const FString& Operation, const TSharedRef<FJsonObject>& Envelope)>;

    explicit FGHSInventoryApi(FOnResponse InOnResponse, FString InWarehouseId = TEXT("108"));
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
    int64 FirstBoundLocationId = 0;
    TSharedRef<FJsonObject> LookupLocations(const FString& Query) const;
    FOnResponse OnResponse;
    TSharedRef<FWarehouseJsonHttpClient> Http;
};
