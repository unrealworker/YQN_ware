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

double WarehouseJson::RetryDelay(const FString& Header)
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

namespace
{
FWarehouseJsonHttpResult Decode(int32 Status, const FString& Body, const FString& RetryAfter)
{
    FWarehouseJsonHttpResult Result;
    Result.Status = Status;
    Result.RetryAfterSeconds = WarehouseJson::RetryDelay(RetryAfter);
    if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Body), Result.Json) || !Result.Json ||
        (Result.Json->Type != EJson::Object && Result.Json->Type != EJson::Array))
        Result.Error = TEXT("invalid_json_response");
    else if (Result.Json->Type == EJson::Object)
        Result.Data = Result.Json->AsObject();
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
    FWarehouseJsonRequest Options;
    Options.Url = Url;
    Options.TimeoutSeconds = TimeoutSeconds;
    Send(RequestId, Options, MoveTemp(OnComplete));
}

void FWarehouseJsonHttpClient::Send(const FString& RequestId, const FWarehouseJsonRequest& Options, FOnComplete OnComplete)
{
    if (!Options.Url.StartsWith(TEXT("https://")) || !FMath::IsFinite(Options.TimeoutSeconds) ||
        Options.TimeoutSeconds <= 0 || Options.MaxResponseBytes <= 0 ||
        Options.BearerToken.Contains(TEXT("\r")) || Options.BearerToken.Contains(TEXT("\n")) ||
        Options.IdempotencyKey.Contains(TEXT("\r")) || Options.IdempotencyKey.Contains(TEXT("\n")))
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
    Http->SetURL(Options.Url);
    Http->SetVerb(Options.bPost ? TEXT("POST") : TEXT("GET"));
    Http->SetHeader(TEXT("Accept"), TEXT("application/json"));
    if (!Options.BearerToken.IsEmpty()) Http->SetHeader(TEXT("Authorization"), TEXT("Bearer ") + Options.BearerToken);
    if (!Options.IdempotencyKey.IsEmpty()) Http->SetHeader(TEXT("Idempotency-Key"), Options.IdempotencyKey);
    if (Options.bPost && !Options.Body.IsEmpty())
    {
        Http->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
        Http->SetContentAsString(Options.Body);
    }
    Http->SetTimeout(Options.TimeoutSeconds);
    // The HTTP worker owns writes until completion. Reject oversized responses during transfer.
    struct FBuffer { TArray<uint8> Bytes; bool bOverflow = false; };
    const auto Buffer = MakeShared<FBuffer, ESPMode::ThreadSafe>();
    const bool bStreaming = Http->SetResponseBodyReceiveStreamDelegateV2(FHttpRequestStreamDelegateV2::CreateLambda(
        [Buffer, Max = Options.MaxResponseBytes](void* Data, int64& Length)
        {
            if (Length < 0 || Length > Max - Buffer->Bytes.Num())
            {
                Buffer->bOverflow = true;
                Length = 0;
                return;
            }
            Buffer->Bytes.Append(static_cast<const uint8*>(Data), int32(Length));
        }));
    if (!bStreaming)
    {
        OnComplete({0, TEXT("response_stream_unavailable")});
        return;
    }
    Http->SetDelegateThreadPolicy(EHttpRequestDelegateThreadPolicy::CompleteOnGameThread);
    Http->OnProcessRequestComplete().BindLambda(
        [Weak = AsWeak(), RequestId, Buffer, OnComplete](FHttpRequestPtr Request, FHttpResponsePtr Response, bool bConnected)
        {
            const auto Self = Weak.Pin();
            if (!Self || Self->Pending.FindRef(RequestId) != Request) return;
            if (Buffer->bOverflow || !bConnected || !Response)
            {
                Self->Pending.Remove(RequestId);
                const bool bTimedOut = Request->GetFailureReason() == EHttpFailureReason::TimedOut;
                if (Buffer->bOverflow) OnComplete({413, TEXT("response_too_large")});
                else OnComplete({0, bTimedOut ? TEXT("timeout") : TEXT("connection_failed")});
                return;
            }
            const int32 Status = Response->GetResponseCode();
            const FString RetryAfter = Response->GetHeader(TEXT("Retry-After"));
            // Hold the completed response while decoding, without blocking a frame on large detail lists.
            FString ETag = Response->GetHeader(TEXT("ETag"));
            if (ETag.Len() > 256) ETag.Reset();
            AsyncTask(ENamedThreads::AnyBackgroundThreadNormalTask, [Weak, RequestId, Request, Buffer, ETag, Status, RetryAfter, OnComplete]()
            {
                const int32 Size = Buffer->Bytes.Num();
                Buffer->Bytes.Add(0);
                const auto Utf16 = StringCast<TCHAR>(reinterpret_cast<const UTF8CHAR*>(Buffer->Bytes.GetData()), Size);
                auto Result = Decode(Status, FString(Utf16.Length(), Utf16.Get()), RetryAfter);
                Result.ETag = ETag;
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
    const auto Chunk = Decode(200, TEXT("[{\"event_id\":\"1\"}]"), TEXT(""));
    TestTrue(TEXT("Chunk preserves array root"), Chunk.Error.IsEmpty() && Chunk.Json && Chunk.Json->Type==EJson::Array);
    TestEqual(TEXT("Invalid JSON is an explicit error"), Decode(200, TEXT("<html>"), TEXT("")).Error, FString(TEXT("invalid_json_response")));
    return true;
}
#endif
