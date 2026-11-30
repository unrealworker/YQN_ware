#include "WarehouseJsonHttpClient.h"
#include "Algo/AllOf.h"
#include "Async/Async.h"
#include "HttpModule.h"
#include "Interfaces/IHttpResponse.h"
#include "Misc/DateTime.h"
#include "Serialization/JsonSerializer.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Tests/GHSAutomationTestFlags.h"
#endif

TSharedPtr<FJsonObject> WarehouseJson::ParseObject(const FString& Text)
{
    TSharedPtr<FJsonObject> Object;
    return FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Object) ? Object : nullptr;
}

namespace
{
double RetryDelay(const FString& Header)
{
    const FString Value = Header.TrimStartAndEnd();
    if (Value.IsEmpty()) return 0;
    if (Algo::AllOf(Value, [](TCHAR Ch){ return Ch >= '0' && Ch <= '9'; }))
    {
        const double Seconds = FCString::Atod(*Value);
        return FMath::IsFinite(Seconds) ? Seconds : 0;
    }
    FDateTime RetryAt;
    return FDateTime::ParseHttpDate(Value, RetryAt)
        ? FMath::Max(0., FMath::CeilToDouble((RetryAt - FDateTime::UtcNow()).GetTotalSeconds())) : 0.;
}

FWarehouseJsonHttpResult Decode(int32 Status, const FString& Body, const FString& RetryAfter)
{
    FWarehouseJsonHttpResult Result;
    Result.Status = Status;
    Result.RetryAfterSeconds = RetryDelay(RetryAfter);
    Result.Data = WarehouseJson::ParseObject(Body);
    if (!Result.Data)
        Result.Error = TEXT("invalid_json_response");
    if (!EHttpResponseCodes::IsOk(Status))
        Result.Error = FString::Printf(TEXT("http_%d"), Status);
    return Result;
}
}

FWarehouseJsonHttpClient::~FWarehouseJsonHttpClient()
{
    for (const auto& Pair : Pending)
    {
        Pair.Value->OnProcessRequestComplete().Unbind();
        Pair.Value->CancelRequest();
    }
}

void FWarehouseJsonHttpClient::Get(const FString& RequestId, const FString& Url, FOnComplete OnComplete, float TimeoutSeconds)
{
    if (!Url.StartsWith(TEXT("https://")) || !FMath::IsFinite(TimeoutSeconds) || TimeoutSeconds <= 0)
    {
        OnComplete({0, TEXT("invalid_http_request")});
        return;
    }
    if (Pending.Contains(RequestId)) return;
    if (Pending.Num() >= 8)
    {
        OnComplete({429, TEXT("too_many_pending_requests"), nullptr, 1});
        return;
    }
    const auto Http = FHttpModule::Get().CreateRequest();
    Http->SetURL(Url);
    Http->SetVerb(TEXT("GET"));
    Http->SetHeader(TEXT("Accept"), TEXT("application/json"));
    Http->SetTimeout(TimeoutSeconds);
    Http->SetDelegateThreadPolicy(EHttpRequestDelegateThreadPolicy::CompleteOnGameThread);
    Http->OnProcessRequestComplete().BindLambda(
        [Weak = AsWeak(), RequestId, OnComplete](FHttpRequestPtr Request, FHttpResponsePtr Response, bool bConnected)
        {
            const auto Self = Weak.Pin();
            if (!Self || Self->Pending.FindRef(RequestId) != Request) return;
            if (!bConnected || !Response)
            {
                Self->Pending.Remove(RequestId);
                const bool bTimedOut = Request->GetFailureReason() == EHttpFailureReason::TimedOut;
                OnComplete({0, bTimedOut ? TEXT("timeout") : TEXT("connection_failed")});
                return;
            }
            const int32 Status = Response->GetResponseCode();
            const FString RetryAfter = Response->GetHeader(TEXT("Retry-After"));
            // Hold the completed response while decoding, without blocking a frame on large detail lists.
            AsyncTask(ENamedThreads::AnyBackgroundThreadNormalTask, [Weak, RequestId, Request, Response, Status, RetryAfter, OnComplete]()
            {
                auto Result = Decode(Status, Response->GetContentAsString(), RetryAfter);
                AsyncTask(ENamedThreads::GameThread, [Weak, RequestId, Request, OnComplete, Result = MoveTemp(Result)]() mutable
                {
                    const auto Client = Weak.Pin();
                    if (Client && Client->Pending.FindRef(RequestId) == Request && Client->Pending.Remove(RequestId))
                        OnComplete(MoveTemp(Result));
                });
            });
        });
    Pending.Add(RequestId, Http);
    if (!Http->ProcessRequest() && Pending.Remove(RequestId)) OnComplete({0, TEXT("request_start_failed")});
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWarehouseJsonHttpTest, "GHS.Inventory.Live.JsonHttp",
    GHSAutomationTests::ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FWarehouseJsonHttpTest::RunTest(const FString&)
{
    const auto Success = Decode(200, TEXT("{\"value\":null}"), TEXT(""));
    TestTrue(TEXT("Successful response returns parsed object"), Success.Error.IsEmpty() && Success.Data && Success.Data->HasTypedField<EJson::Null>(TEXT("value")));
    const auto Limited = Decode(429, TEXT("{\"message\":\"busy\"}"), TEXT("5"));
    TestEqual(TEXT("HTTP failure preserves status"), Limited.Status, 429);
    TestTrue(TEXT("HTTP failure retains structured body"), Limited.Data.IsValid() && !Limited.Error.IsEmpty());
    TestEqual(TEXT("Retry-After seconds"), Limited.RetryAfterSeconds, 5.);
    TestEqual(TEXT("Invalid JSON is an explicit error"), Decode(200, TEXT("<html>"), TEXT("")).Error, FString(TEXT("invalid_json_response")));
    return true;
}
#endif
