#pragma once

#include "CoreMinimal.h"

class FJsonObject;
class FWarehouseJsonHttpClient;

/** Read-only inventory transport shared by the business panel and its scene. */
class FGHSInventoryApi : public TSharedFromThis<FGHSInventoryApi>
{
public:
    using FOnResponse = TFunction<void(const FString& Operation, const TSharedRef<FJsonObject>& Envelope)>;

    explicit FGHSInventoryApi(FOnResponse InOnResponse);
    void Request(const FJsonObject& Command);

private:
    FString Origin;
    FOnResponse OnResponse;
    TSharedRef<FWarehouseJsonHttpClient> Http;
};
