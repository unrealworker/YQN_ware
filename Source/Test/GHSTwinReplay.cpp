#include "GHSTwinHUDWidget.h"
#include "GHSOrderReplaySession.h"
#include "GHSWarehousePlayerController.h"
#include "GHSWarehouseCameraPawn.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Components/CanvasPanelSlot.h"
#include "Camera/CameraComponent.h"
#include "Engine/GameViewportClient.h"
#include "Framework/Application/SlateApplication.h"

namespace
{
FString WriteJson(const TSharedRef<FJsonObject>& Value)
{FString Json;FJsonSerializer::Serialize(Value,TJsonWriterFactory<>::Create(&Json));return Json;}
FString JString(const FString& Value)
{auto Object=MakeShared<FJsonObject>();Object->SetStringField(TEXT("v"),Value);return WriteJson(Object);}
}
UGHSOrderReplaySession* UGHSTwinHUDWidget::ReplaySession() const
{const auto* PC=Cast<AGHSWarehousePlayerController>(GetOwningPlayer());return UsesGHSScene() && PC?PC->OrderReplay.Get():nullptr;}
bool UGHSTwinHUDWidget::IsReplayActive() const {const auto* Session=ReplaySession();return Session && Session->IsReplaying();}
FString UGHSTwinHUDWidget::GetReplayState() const
{const auto* Session=ReplaySession();return Session?Session->GetStateJson():TEXT("{\"active\":false}");}
void UGHSTwinHUDWidget::PushReplayState()
{
    const FString Script=TEXT("window.twinReplayReceive && window.twinReplayReceive(")+GetReplayState()+TEXT(");");
    if(Panel && bBrowserReady) Panel->Evaluate(Script);
    if(ReplayOverlay && bReplayOverlayReady) ReplayOverlay->Evaluate(Script);
    SyncReplayExitLayer(Script);
}

void UGHSTwinHUDWidget::SyncReplayExitLayer(const FString& StateScript)
{
    auto* Session=ReplaySession();
    if(!Session || !Session->IsExitPending()) { RemoveReplayExitLayer();return; }
    if(!ReplayExitLayer)
    {
        auto* ViewportClient=GetWorld()?GetWorld()->GetGameViewport():nullptr;
        if(!ViewportClient) return;
        ReplayExitBrowser=NewObject<UGHSTwinBrowser>(this);
        ReplayExitBrowser->Document=TEXT("replay-exit.html");
        ReplayExitBrowser->bTransparent=true;
        ReplayExitLayer=ReplayExitBrowser->TakeWidget();
        ReplayExitBrowser->Bind(this);
        BeforeReplayExitFocus=FSlateApplication::Get().GetKeyboardFocusedWidget();
        ReplayExitViewport=ViewportClient;
        // The warehouse paints its native header and POIs above its own widget tree.
        ViewportClient->AddViewportWidgetContent(ReplayExitLayer.ToSharedRef(),52);
        FSlateApplication::Get().SetKeyboardFocus(ReplayExitLayer,EFocusCause::SetDirectly);
    }
    if(bReplayExitReady && !LastReplayExitSize.Equals(ViewSize,.01))
    {
        LastReplayExitSize=ViewSize;
        ReplayExitBrowser->Evaluate(FString::Printf(TEXT("window.twinSetViewport(%.4f,%.4f);"),ViewSize.X,ViewSize.Y)+StateScript);
    }
}

void UGHSTwinHUDWidget::RemoveReplayExitLayer()
{
    if(!ReplayExitLayer) return;
    if(auto* ViewportClient=ReplayExitViewport.Get()) ViewportClient->RemoveViewportWidgetContent(ReplayExitLayer.ToSharedRef());
    if(FSlateApplication::IsInitialized())
        if(auto Focus=BeforeReplayExitFocus.Pin()) FSlateApplication::Get().SetKeyboardFocus(Focus,EFocusCause::SetDirectly);
    ReplayExitLayer.Reset();ReplayExitBrowser=nullptr;BeforeReplayExitFocus.Reset();ReplayExitViewport.Reset();
    LastReplayExitSize=FVector2D::ZeroVector;bReplayExitReady=false;
}
bool UGHSTwinHUDWidget::GuardReplayOperation(const FString& Json,const FString& Title)
{
    auto* Session=ReplaySession();if(!Session || !Session->IsReplaying()) return false;
    TSharedPtr<FJsonObject> Object;FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Object);
    if(!Object.IsValid()) return true;
    FString Action,Page;Object->TryGetStringField(TEXT("action"),Action);Object->TryGetStringField(TEXT("page"),Page);
    FString Target=Title;
    if(Target.IsEmpty())
    {
        if(Action==TEXT("navigate"))
        {
            static const TMap<FString,FString> Names{{TEXT("overview"),TEXT("总览")},{TEXT("inventory"),TEXT("库存")},{TEXT("orders"),TEXT("订单")},{TEXT("devices"),TEXT("设备")},{TEXT("alerts"),TEXT("告警")},{TEXT("trace"),TEXT("重新选择时间")},{TEXT("scene"),TEXT("场景设置")},{TEXT("settings"),TEXT("场景设置")}};
            Target=Names.FindRef(Page);
        }
        else if(Action==TEXT("returnWarehouseSelection")) Target=TEXT("仓库选择");
        else if(Action==TEXT("overview")) Target=TEXT("全景视角");
        else if(Action==TEXT("select") || Action==TEXT("focus")) Target=TEXT("设备定位");
        else if(Action==TEXT("preset")) Target=TEXT("预设视角");
        else if(Action==TEXT("viewMode"))
        {
            FString Mode;Object->TryGetStringField(TEXT("value"),Mode);
            Target=Mode==TEXT("2d")?TEXT("二维视图"):TEXT("三维视图");
        }
        else Target=TEXT("原场景操作");
    }
    Session->RequestExit(Json,TEXT("停止追溯并前往")+Target+TEXT("？"),TEXT("停止并前往")+Target);
    PushReplayState();return true;
}
void UGHSTwinHUDWidget::ReplayOverview()
{
    auto* Session=ReplaySession();if(!Session || !Session->IsReplaying() || Session->IsExitPending()) return;
    const FVector4 Rect=GetReplaySceneRect();const FVector2D Position(Rect.X,Rect.Y),Size(Rect.Z,Rect.W),Center=Position+Size*.5;
    Session->Follow(TEXT(""),ViewSize,Center);
    if(auto* Camera=Cast<AGHSWarehouseCameraPawn>(GetOwningPlayerPawn()))
    {
        const FBox Bounds=Session->GetWorkAreaBounds();const FRotator Rotation(-58,-90,0);
        const float Distance=Camera->CalculateFramingDistance(Bounds,Rotation,Camera->WarehouseCamera->FieldOfView,ViewSize,FBox2D(Position,Position+Size));
        if(Distance>0) Camera->FocusOnTarget(Bounds.GetCenter(),Distance,Rotation,ViewSize,Center);
    }
}
FVector4 UGHSTwinHUDWidget::GetReplaySceneRect() const
{
    // Follow framing uses the drawer's current eased edge, not Layout's discrete
    // input bounds. Re-focusing here would reset the user's orbit and zoom.
    const auto Expanded=PanelMotion.LayoutFor(ViewSize);
    const auto Collapsed=PanelMotion.LayoutFor(ViewSize,true);
    const FVector2D Size=FMath::Lerp(Collapsed.SceneSize,Expanded.SceneSize,double(PanelMotion.Progress));
    const double Side=FMath::Min(28.,Size.X*.06),Top=FMath::Min(72.,Size.Y*.12);
    const double Bottom=PanelMotion.ReplayTransportPosition(ViewSize).Y-12;
    return FVector4(Expanded.ScenePosition.X+Side,Expanded.ScenePosition.Y+Top,
        FMath::Max(64.,Size.X-Side*2),FMath::Max(1.,Bottom-Expanded.ScenePosition.Y-Top));
}
bool UGHSTwinHUDWidget::HandleReplayCommand(const FString& Action,const TSharedPtr<FJsonObject>& Object)
{
    auto* Session=ReplaySession();if(!Session) return false;
    FString Id;Object->TryGetStringField(TEXT("id"),Id);
    const FVector4 Rect=GetReplaySceneRect();const FVector2D Center(Rect.X+Rect.Z*.5,Rect.Y+Rect.W*.5);
    if(Action==TEXT("replayReady")) {bReplayOverlayReady=true;LastReplayViewport=FVector2D::ZeroVector;PushReplayState();return true;}
    if(Action==TEXT("replayExitReady")) {bReplayExitReady=true;LastReplayExitSize=FVector2D::ZeroVector;PushReplayState();return true;}
    if(Action==TEXT("replayStart"))
    {
        if(Session->IsReplaying()) {GuardReplayOperation(TEXT("{\"action\":\"navigate\",\"page\":\"trace\"}"),TEXT("重新选择订单"));return true;}
        FString Order,Start,End;Object->TryGetStringField(TEXT("orderId"),Order);Object->TryGetStringField(TEXT("startUtc"),Start);Object->TryGetStringField(TEXT("endUtc"),End);
        if(auto* PC=Cast<AGHSWarehousePlayerController>(GetOwningPlayer())) PC->CancelCameraDrag();
        SceneData.CaptureVisibilityOverrides();
        if(Session->Start(Order,Start,End))
        {
            PreReplaySelectedId=SelectedId;PreReplayRegionId=ActiveRegionId;
            SelectedId.Empty();ActiveRegionId.Empty();PendingInteriorAction.Empty();PendingInteriorId.Empty();
            bSelectedScreenBoundsValid=false;bWarehousePOIVisible=false;
            ClearReplayPOIs();
            SetSearchOpen(false);bWarehouseMenuOpen=false;
            ReplayOverview();
        }
    }
    else if(Action==TEXT("replayPlay")) Session->Play();
    else if(Action==TEXT("replayPause")) Session->Pause();
    else if(Action==TEXT("replaySeek")) {double Time;if(Object->TryGetNumberField(TEXT("time"),Time)) Session->Seek(Time);}
    else if(Action==TEXT("replayRate")) {double Rate;if(Object->TryGetNumberField(TEXT("rate"),Rate)) Session->SetRate(Rate);}
    else if(Action==TEXT("replaySelect")) Session->Select(Id);
    else if(Action==TEXT("replayFollow")) Session->Follow(Id,ViewSize,Center);
    else if(Action==TEXT("replayTrails")) {FString Mode;if(Object->TryGetStringField(TEXT("mode"),Mode)) Session->SetTrails(Mode);}
    else if(Action==TEXT("replayEvents"))
    {double Start=0,End=0;bool Reset=false;Object->TryGetNumberField(TEXT("start"),Start);Object->TryGetNumberField(TEXT("end"),End);Object->TryGetBoolField(TEXT("reset"),Reset);Session->SetEventWindow(Start,End,Reset);}
    else if(Action==TEXT("replayOverview")) ReplayOverview();
    else if(Action==TEXT("replayEndRequest"))
        Session->RequestExit(TEXT("{\"action\":\"replayEnd\"}"),TEXT("停止追溯？"),TEXT("停止并恢复场景"));
    else if(Action==TEXT("replayLeave"))
    {
        FString Title;Object->TryGetStringField(TEXT("title"),Title);
        GuardReplayOperation(WriteJson(Object.ToSharedRef()),Title.IsEmpty()?TEXT("其他操作"):Title);
    }
    else if(Action==TEXT("replayExitCancel")) Session->CancelExit();
    else if(Action==TEXT("replayExitConfirm"))
    {
        if(!Session->IsExitPending()) return true;
        const FString Pending=Session->ConfirmExit();
        if(!Session->IsReplaying())
        {
            ClearReplayPOIs();SelectedId=PreReplaySelectedId;ActiveRegionId=PreReplayRegionId;POICadence.Invalidate();
            // Resume catalogue refresh only after source instance/visibility restoration.
            NextRefresh=0;PushSceneControls(TEXT(""),true);PushReplayState();
        }
        TSharedPtr<FJsonObject> Intent;
        if(FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Pending),Intent) && Intent.IsValid())
        {
            FString PendingAction;Intent->TryGetStringField(TEXT("action"),PendingAction);
            if(PendingAction==TEXT("replayLeave"))
            {
                FString Token;Intent->TryGetStringField(TEXT("token"),Token);
                if(Panel) Panel->Evaluate(TEXT("window.twinReplayContinue && window.twinReplayContinue((")+JString(Token)+TEXT(").v);"));
            }
            else if(PendingAction==TEXT("navigate")) {FString Page;Intent->TryGetStringField(TEXT("page"),Page);Navigate(Page);}
            else if(PendingAction==TEXT("replayEnd")) {if(Panel) Panel->Evaluate(TEXT("window.twinNavigate && window.twinNavigate('trace');"));}
            else Command(Pending);
        }
    }
    PushReplayState();return true;
}
