#pragma once

#include "CoreMinimal.h"
#include "Interfaces/IHttpRequest.h"

class FJsonObject;

namespace WarehouseJson
{
    /** Parse a UTF-16 JSON document with an object at its root. */
    TEST_API TSharedPtr<FJsonObject> ParseObject(const FString& Text);
}

struct FWarehouseJsonHttpResult
{
    int32 Status = 0;
    FString Error;
    TSharedPtr<FJsonObject> Data;
    double RetryAfterSeconds = 0;
};

/** Asynchronous HTTPS GET for JSON objects. Own on the game thread. Destroying the client cancels pending callbacks. */
class TEST_API FWarehouseJsonHttpClient : public TSharedFromThis<FWarehouseJsonHttpClient>
{
public:
    using FOnComplete = TFunction<void(FWarehouseJsonHttpResult)>;
    ~FWarehouseJsonHttpClient();

    /** RequestId correlates in-flight calls within this client. */
    void Get(const FString& RequestId, const FString& Url, FOnComplete OnComplete, float TimeoutSeconds = 15.f);

private:
    TMap<FString,FHttpRequestPtr> Pending;
};
