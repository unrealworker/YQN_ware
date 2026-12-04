#pragma once

#include "CoreMinimal.h"
#include "Interfaces/IHttpRequest.h"

class FJsonObject;
class FJsonValue;

namespace WarehouseJson
{
    /** Parse a UTF-16 JSON document with an object at its root. */
    TEST_API TSharedPtr<FJsonObject> ParseObject(const FString& Text);
    TEST_API double RetryDelay(const FString& Header);
}

struct FWarehouseJsonHttpResult
{
    int32 Status = 0;
    FString Error;
    TSharedPtr<FJsonObject> Data;
    double RetryAfterSeconds = 0;
    TSharedPtr<FJsonValue> Json;
    FString ETag;
};

struct FWarehouseJsonRequest
{
    FString Url;
    bool bPost = false;
    FString Body;
    FString IdempotencyKey;
    FString BearerToken;
    float TimeoutSeconds = 15.f;
    int32 MaxResponseBytes = 8 * 1024 * 1024;
};

/** Asynchronous HTTPS JSON transport. Own on the game thread. */
class TEST_API FWarehouseJsonHttpClient : public TSharedFromThis<FWarehouseJsonHttpClient>
{
public:
    using FOnComplete = TFunction<void(FWarehouseJsonHttpResult)>;
    ~FWarehouseJsonHttpClient();

    /** RequestId correlates in-flight calls within this client. */
    void Get(const FString& RequestId, const FString& Url, FOnComplete OnComplete, float TimeoutSeconds = 15.f);
    void Send(const FString& RequestId, const FWarehouseJsonRequest& Options, FOnComplete OnComplete);

private:
    TMap<FString,FHttpRequestPtr> Pending;
};
