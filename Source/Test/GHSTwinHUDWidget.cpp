#include "GHSTwinHUDWidget.h"
#include "GHSInventoryApi.h"
#include "MPRFloorInventory.h"
#include "MPRRackInventory.h"
#include "MPRInventoryHit.h"
#include "GHSWarehouseRegistry.h"
#include "GHSGlobeNavigation.h"
#include "Kismet/GameplayStatics.h"
#include "GHSWarehousePlayerController.h"
#include "GHSWarehouseCameraPawn.h"
#include "GHSWarehouseRoofComponent.h"
#include "GHSStorageCapacityComponent.h"
#include "GHSOrderReplaySession.h"
#include "GHSOrderReplayActor.h"
#include "GHSReplayPOILayout.h"
#include "GHSHUDMotion.h"
#include "Blueprint/WidgetTree.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/EditableTextBox.h"
#include "SWebBrowser.h"
#include "WebBrowserModule.h"
#include "Misc/Paths.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/EngineVersionComparison.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Rendering/DrawElements.h"
#include "GameFramework/SpringArmComponent.h"
#include "Camera/CameraComponent.h"
#include "Framework/Application/SlateApplication.h"
#include "Fonts/FontMeasure.h"
#include "Widgets/Input/SEditableText.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Layout/SBorder.h"
#include "Brushes/SlateNoResource.h"
#include "Widgets/Text/SlateEditableTextLayout.h"
#include "GenericPlatform/ITextInputMethodSystem.h"
#include "GenericPlatform/GenericPlatformHttp.h"
#include "Engine/GameViewportClient.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif

namespace
{
FLinearColor C(const TCHAR* Hex) { return FLinearColor::FromSRGBColor(FColor::FromHex(Hex)); }
bool Inside(FVector2D P, FVector2D At, FVector2D Size) { return P.X>=At.X && P.Y>=At.Y && P.X<At.X+Size.X && P.Y<At.Y+Size.Y; }
const FString* DeviceTypeLabel(const FString& Kind)
{
    static const TMap<FString,FString> Names = {
        {TEXT("agv"),TEXT("AGV")},{TEXT("forklift"),TEXT("人工叉车")},{TEXT("stacker"),TEXT("堆高车")},
        {TEXT("truck"),TEXT("装卸车")},{TEXT("charger"),TEXT("充电设施")}
    };
    return Names.Find(Kind);
}
const FVector2D WarehousePOISize(200,58);
const FVector2D WarehouseMenuSize(178,132);
const FVector2D ReplayRouteSize(285,42);
const FVector2D ReplayRouteButtons[]={{110,48},{162,64},{229,44}};
const TCHAR* const ReplayRouteModes[]={TEXT("all"),TEXT("selected"),TEXT("off")};
FVector2D ReplayRoutePosition(const FGHSTwinLayout& Layout)
{
    // A small scene places search beside its left edge; stack the controls in that case.
    return Layout.ScenePosition+FVector2D(20,Layout.SceneSize.X<670 ? 70 : 25);
}
const FSlateFontInfo& Font(int32 Size)
{
    static const FString Path=FPaths::ProjectContentDir()/TEXT("GHSNormalWarehouse/HUD/Fonts/DroidSansFallback.ttf");
    static TMap<int32,FSlateFontInfo> Fonts;
    if(const auto* Existing=Fonts.Find(Size)) return *Existing;
    return Fonts.Add(Size,FSlateFontInfo(Path,Size));
}
const TArray<FVector2D>& UnitAnchorEllipse()
{
    static const TArray<FVector2D> Points=[]()
    {
        TArray<FVector2D> Result;Result.Reserve(25);
        for(int32 I=0;I<=24;++I) {const double A=I*2*PI/24;Result.Add(FVector2D(FMath::Cos(A)*12,FMath::Sin(A)*5));}
        return Result;
    }();
    return Points;
}
}

class SGHSTwinEditableText : public SEditableText
{
public:
    TWeakObjectPtr<UGHSTwinHUDWidget> Owner;
    bool IsComposing() const
    {
#if UE_VERSION_OLDER_THAN(5, 8, 0)
        return EditableTextLayout && EditableTextLayout->GetTextInputMethodContext()->IsComposing();
#else
        // UE 5.8 retains the old pointer only as an unset editor-only compatibility field.
        return SlateEditableTextLayout.GetTextInputMethodContext()->IsComposing();
#endif
    }
protected:
    virtual FReply OnFocusReceived(const FGeometry& Geometry,const FFocusEvent& Event) override
    { if(Owner.IsValid()) Owner->SetSearchOpen(true); return SEditableText::OnFocusReceived(Geometry,Event); }
    virtual FReply OnKeyDown(const FGeometry& Geometry,const FKeyEvent& Event) override
    {
        // Candidate navigation and Enter belong to Windows while IME is composing.
        if(!IsComposing() && Owner.IsValid() && Event.GetKey()!=EKeys::Enter && Owner->HandleSearchKey(Event.GetKey())) return FReply::Handled();
        return SEditableText::OnKeyDown(Geometry,Event);
    }
};

#if WITH_DEV_AUTOMATION_TESTS
namespace
{
class SGHSTwinIMEProbe : public SGHSTwinEditableText
{
public:
    TSharedRef<ITextInputMethodContext> GetActiveIMEContext() const
    {
#if UE_VERSION_OLDER_THAN(5, 8, 0)
        return EditableTextLayout->GetTextInputMethodContext();
#else
        return SlateEditableTextLayout.GetTextInputMethodContext();
#endif
    }
};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSTwinSearchIMELayout,
    "GHS.TwinUI.Search.IMECompositionUsesActiveLayout",
    EAutomationTestFlags::EditorContext|EAutomationTestFlags::ClientContext|EAutomationTestFlags::ProductFilter)
bool FGHSTwinSearchIMELayout::RunTest(const FString&)
{
    if(!FSlateApplication::IsInitialized())
    {
        AddError(TEXT("Slate must be initialized to verify the actual IME composition context."));
        return false;
    }
    const auto Input=SNew(SGHSTwinIMEProbe).Text(FText::FromString(TEXT("仓库"))).Font(Font(13));
    const auto Context=Input->GetActiveIMEContext();
    TestFalse(TEXT("Idle text is not composing"),Input->IsComposing());
    Context->BeginComposition();
    TestTrue(TEXT("The search guard sees the real IME composition start"),Input->IsComposing());
    Context->UpdateCompositionRange(0,2);
    TestTrue(TEXT("Candidate updates keep search submission and navigation guarded"),Input->IsComposing());
    Context->EndComposition();
    TestFalse(TEXT("Committed IME text releases the search guard"),Input->IsComposing());
    Context->BeginComposition();
    TestTrue(TEXT("A subsequent composition is detected without recreating the widget"),Input->IsComposing());
    Context->EndComposition();
    TestFalse(TEXT("The second composition also releases the guard"),Input->IsComposing());
    return true;
}
#endif

TSharedRef<SWidget> UGHSTwinSearchInput::RebuildWidget()
{
    static const FSlateRoundedBoxBrush Background(FLinearColor::White,16.f,C(TEXT("DADDE3")),1.f);
    static const FButtonStyle ClearStyle=FButtonStyle().SetNormal(FSlateNoResource()).SetHovered(FSlateNoResource()).SetPressed(FSlateNoResource()).SetDisabled(FSlateNoResource());
    SAssignNew(Editor,SGHSTwinEditableText)
        .Font(Font(13)).ColorAndOpacity(C(TEXT("25364B")))
        .HintText(FText::FromString(TEXT("搜索设备、货位或物料")))
        .ClearKeyboardFocusOnCommit(false)
        .OnTextChanged_Lambda([this](const FText& Value){if(SearchOwner.IsValid()) SearchOwner->SearchChanged(Value);})
        .OnTextCommitted_Lambda([this](const FText& Value,ETextCommit::Type Method){if(SearchOwner.IsValid()) SearchOwner->SearchCommitted(Value,Method);});
    Editor->Owner=SearchOwner;
    return SNew(SBorder).BorderImage(&Background).Padding(FMargin(16,8)).VAlign(VAlign_Center)
    [SNew(SHorizontalBox)
        +SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)[Editor.ToSharedRef()]
        +SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(12,0,0,0)
        [SNew(SButton).ButtonStyle(&ClearStyle).ContentPadding(0)
            .IsEnabled_Lambda([this](){return Editor && !Editor->GetText().IsEmpty();})
            .OnClicked_Lambda([this](){if(SearchOwner.IsValid()) SearchOwner->SetSearchOpen(true);if(Editor) Editor->SetText(FText::GetEmpty());return FReply::Handled();})
            [SNew(STextBlock).Font(Font(11)).ColorAndOpacity(C(TEXT("356BFA")))
                .Text_Lambda([this](){return FText::FromString(Editor && !Editor->GetText().IsEmpty()?TEXT("清除"):TEXT("GHS"));})]]];
}
void UGHSTwinSearchInput::Bind(UGHSTwinHUDWidget* Owner) { SearchOwner=Owner;if(Editor) Editor->Owner=Owner; }
void UGHSTwinSearchInput::SetText(const FString& Value) { if(Editor) Editor->SetText(FText::FromString(Value)); }
bool UGHSTwinSearchInput::IsComposing() const { return Editor && Editor->IsComposing(); }
bool UGHSTwinSearchInput::HasInputFocus() const { return Editor && Editor->HasKeyboardFocus(); }
void UGHSTwinSearchInput::ReleaseSlateResources(bool bChildren) { Super::ReleaseSlateResources(bChildren);Editor.Reset(); }

TSharedRef<SWidget> UGHSTwinBrowser::RebuildWidget()
{
    // Direct Slate hosting does not load the WebBrowserWidget plugin's startup hook.
    IWebBrowserModule::Get();
    FString File = FPaths::ConvertRelativePathToFull(FPaths::ProjectContentDir()/TEXT("GHSTwinUI/web")/Document);
    File.ReplaceInline(TEXT("\\"),TEXT("/"));
    SAssignNew(Browser,SWebBrowser)
        .InitialURL(TEXT("file:///")+File).ShowControls(false).ShowAddressBar(false)
        .SupportsTransparency(bTransparent).ShowInitialThrobber(!bTransparent).BrowserFrameRate(60)
        .BackgroundColor(bTransparent?FColor::Transparent:FColor(244,246,249))
        .OnBeforePopup_Lambda([](FString,FString){return true;})
        .OnBeforeNavigation_Lambda([](const FString& URL,const FWebNavigationRequest&){return !URL.StartsWith(TEXT("file:///"));})
        .OnSuppressContextMenu_Lambda([](){return true;})
        .OnLoadCompleted_Lambda([](){UE_LOG(LogTemp,Display,TEXT("GHS_TWIN_BROWSER_DOCUMENT_LOADED"));})
        .OnLoadError_Lambda([](){UE_LOG(LogTemp,Error,TEXT("GHS_TWIN_BROWSER_DOCUMENT_FAILED"));});
    if(FSlateApplication::IsInitialized()) Browser->BindInputMethodSystem(FSlateApplication::Get().GetTextInputMethodSystem());
    return Browser.ToSharedRef();
}
void UGHSTwinBrowser::Bind(UObject* Target) { if(Browser) Browser->BindUObject(TEXT("twin"),Target,true); }
void UGHSTwinBrowser::Evaluate(const FString& Script) { if(Browser) Browser->ExecuteJavascript(Script); }
void UGHSTwinBrowser::ReleaseSlateResources(bool bChildren) { if(Browser) Browser->UnbindInputMethodSystem();Super::ReleaseSlateResources(bChildren); Browser.Reset(); }

void UGHSTwinHUDWidget::ConfigureWarehouse(const FGHSGlobeWarehouse& Definition,const FString& Title)
{
    ActiveWarehouseId=Definition.WarehouseId; WarehouseTitle=Title;
    if(!Title.Split(TEXT(" · "),&WarehouseBrand,nullptr)) WarehouseBrand=Title;
    if(!Definition.Address.Split(TEXT(", "),&WarehouseStreet,&WarehouseCity)) {WarehouseStreet=Definition.Address;WarehouseCity=Definition.City;}
    WarehouseCity.RemoveFromEnd(TEXT(", USA"));
    WarehouseTimeZone=Definition.RuntimeProfile==TEXT("mpr")?TEXT("America/New_York"):TEXT("America/Los_Angeles");
}
TSharedRef<SWidget> UGHSTwinHUDWidget::RebuildWidget()
{
    if (!WidgetTree) WidgetTree=NewObject<UWidgetTree>(this,TEXT("TwinWidgetTree"));
    UCanvasPanel* Root = WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(),TEXT("TwinCanvas"));
    Root->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    Root->SetClipping(EWidgetClipping::ClipToBounds);
    WidgetTree->RootWidget=Root;
    if(bRoofInspectionOnly) return Super::RebuildWidget();
    Panel=WidgetTree->ConstructWidget<UGHSTwinBrowser>(UGHSTwinBrowser::StaticClass(),TEXT("BusinessPanel"));
    Panel->Document += Panel->Document.Contains(TEXT("?")) ? TEXT("&liveInventory=1") : TEXT("?liveInventory=1");
    Panel->Document+=TEXT("&devicePreviewHost=viewport&warehouseId=")+ActiveWarehouseId;
    if(UsesGHSScene()) Panel->Document+=TEXT("&replayExitHost=viewport");
    PanelSlot=Root->AddChildToCanvas(Panel);
    PanelSlot->SetPosition(FVector2D(1332,68)); PanelSlot->SetSize(FVector2D(588,1012));
    Panel->SetVisibility(ESlateVisibility::Hidden);
    if(!UsesGHSScene()) return Super::RebuildWidget();
    ReplayOverlay=WidgetTree->ConstructWidget<UGHSTwinBrowser>(UGHSTwinBrowser::StaticClass(),TEXT("ReplayTransport"));
    ReplayOverlay->Document=TEXT("replay-overlay.html");ReplayOverlay->bTransparent=true;
    ReplayOverlayClip=WidgetTree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(),TEXT("ReplayTransportClip"));
    ReplayOverlayClip->SetClipping(EWidgetClipping::ClipToBoundsAlways);
    ReplayOverlayClip->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    ReplayOverlaySlot=Root->AddChildToCanvas(ReplayOverlayClip);
    ReplayOverlaySlot->SetPosition(FVector2D(0,914));ReplayOverlaySlot->SetSize(FVector2D(1332,166));
    ReplayBrowserSlot=ReplayOverlayClip->AddChildToCanvas(ReplayOverlay);
    ReplayBrowserSlot->SetPosition(FVector2D::ZeroVector);ReplayBrowserSlot->SetSize(FVector2D(1920,166));
    ReplayOverlay->SetVisibility(ESlateVisibility::Hidden);
    SearchBox=WidgetTree->ConstructWidget<UGHSTwinSearchInput>(UGHSTwinSearchInput::StaticClass(),TEXT("SceneSearch"));
    SearchBox->Bind(this);
    SearchSlot=Root->AddChildToCanvas(SearchBox);
    SearchBox->SetVisibility(ESlateVisibility::Hidden);
    return Super::RebuildWidget();
}
void UGHSTwinHUDWidget::NativeConstruct()
{
    Super::NativeConstruct();
    SetVisibility(ESlateVisibility::SelfHitTestInvisible);
    if (Panel) Panel->Bind(this);
    if (ReplayOverlay) ReplayOverlay->Bind(this);
    bDiagnostics=FParse::Param(FCommandLine::Get(),TEXT("TwinDiagnostics"));
    if(bRoofInspectionOnly) return;
    if (ActiveWarehouseId == TEXT("66"))
    {
        MPRFloorInventory = MakeShared<FMPRFloorInventory>();
        MPRRackInventory = MakeShared<FMPRRackInventory>();
    }
    InventoryApi=MakeShared<FGHSInventoryApi>([Weak=TWeakObjectPtr<UGHSTwinHUDWidget>(this)]
        (const FString& Operation, const TSharedRef<FJsonObject>& Envelope)
    {
        if(auto* HUD=Weak.Get()) HUD->ReceiveInventoryResponse(Operation,Envelope);
    }, ActiveWarehouseId, [Weak = TWeakObjectPtr<UGHSTwinHUDWidget>(this)](auto Snapshot, TFunction<void(int32)> OnApplied)
    {
        auto* Hud = Weak.Get();
        if (!Hud) return false;
        if (Hud->MPRFloorInventory)
        {
            return Hud->MPRFloorInventory->Queue(*Snapshot, [Weak, Snapshot, OnApplied=MoveTemp(OnApplied)](int32 FloorZones) mutable
            {
                auto* View=Weak.Get();
                if (!View || !View->MPRRackInventory) return;
                View->MPRRackInventory->Queue(Snapshot, [FloorZones, OnApplied=MoveTemp(OnApplied)](bool bSuccess)
                {
                    OnApplied(bSuccess ? FloorZones : INDEX_NONE);
                });
            });
        }
        if (!Hud->UsesGHSScene()) return false;
        auto* PC = Cast<AGHSWarehousePlayerController>(Hud->GetOwningPlayer());
        return PC && PC->StorageCapacity && PC->StorageCapacity->QueueInventorySnapshot(MoveTemp(Snapshot), MoveTemp(OnApplied));
    });
    if(UsesGHSScene()) SceneData.Refresh(GetWorld(),true);
    NextRefresh=GetWorld()->GetTimeSeconds()+2;
    UE_LOG(LogTemp,Display,TEXT("GHS_TWIN_UI_STARTED %s"),*GetWorld()->GetMapName());
}
void UGHSTwinHUDWidget::NativeDestruct() { CloseDevicePreview(); RemoveReplayExitLayer(); InventoryApi.Reset(); SceneData.ClearMaterialSelection(); MPRFloorInventory.Reset(); MPRRackInventory.Reset(); SceneData.Refresh(nullptr); PreviousPositions.Empty(); LabelAges.Empty(); Labels.Empty(); VisibleLabels.Empty(); PreviousVisibleLabels.Empty(); Super::NativeDestruct(); }

void UGHSTwinHUDWidget::ReceiveInventoryResponse(const FString& Operation, const TSharedRef<FJsonObject>& Envelope)
{
    bool bSuccess=false;
    const TSharedPtr<FJsonObject>* Data=nullptr;
    if (MPRRackInventory && Operation==TEXT("sceneSync") && Envelope->TryGetBoolField(TEXT("ok"), bSuccess) && bSuccess &&
        Envelope->TryGetObjectField(TEXT("data"), Data) && Data && Data->IsValid())
    {
        (*Data)->SetNumberField(TEXT("rack_mapped_count"),MPRRackInventory->GetMapped());
        (*Data)->SetNumberField(TEXT("rack_occupied_count"),MPRRackInventory->GetOccupied());
    }
    if (Panel)
    {
        FString Json;
        FJsonSerializer::Serialize(Envelope, TJsonWriterFactory<TCHAR,TCondensedJsonPrintPolicy<TCHAR>>::Create(&Json));
        Panel->Evaluate(TEXT("window.twinInventoryResponse && window.twinInventoryResponse(") + Json + TEXT(");"));
    }
}
FString UGHSTwinHUDWidget::GetSnapshot() const
{
    if(UsesGHSScene()) return SceneData.SnapshotJson(SelectedId);
    if(!bRoofInspectionOnly)
    {
        auto Data=MakeShared<FJsonObject>();Data->SetBoolField(TEXT("connected"),GetWorld()!=nullptr);
        Data->SetStringField(TEXT("warehouseId"),ActiveWarehouseId);Data->SetStringField(TEXT("warehouse"),WarehouseBrand);
        Data->SetStringField(TEXT("mapName"),GetWorld()?GetWorld()->GetMapName():FString());
        Data->SetArrayField(TEXT("equipment"),{});Data->SetArrayField(TEXT("facilities"),{});
        if (auto Selection=SceneData.SelectedMaterialDetails(SelectedId)) Data->SetObjectField(TEXT("selection"), Selection);
        FString Json;FJsonSerializer::Serialize(Data,TJsonWriterFactory<>::Create(&Json));return Json;
    }
    auto Snapshot=MakeShared<FJsonObject>();Snapshot->SetStringField(TEXT("mode"),TEXT("roof-inspection"));
    Snapshot->SetStringField(TEXT("warehouse"),WarehouseTitle);
    FString Json;FJsonSerializer::Serialize(Snapshot,TJsonWriterFactory<>::Create(&Json));return Json;
}
void UGHSTwinHUDWidget::EvaluateDiagnostics(const FString& Script,bool bReplay)
{
    auto* Target=bReplay?ReplayOverlay.Get():Panel.Get();
    if(bDiagnostics && Target && Script.Len()<=32768) Target->Evaluate(Script);
}
FString UGHSTwinHUDWidget::GetSceneControlsState() const
{
    auto Json=MakeShared<FJsonObject>();
    const auto* R=Roof();
    const auto* Camera=Cast<AGHSWarehouseCameraPawn>(GetOwningPlayerPawn());
    Json->SetStringField(TEXT("viewMode"),Camera && Camera->IsPlanView()?TEXT("2d"):TEXT("3d"));
    Json->SetBoolField(TEXT("building"),!R || R->IsBuildingVisible());
    Json->SetBoolField(TEXT("racks"),bRacks);Json->SetBoolField(TEXT("equipment"),bEquipment);Json->SetBoolField(TEXT("pois"),bShowPOIs);
    Json->SetStringField(TEXT("density"),Density);Json->SetNumberField(TEXT("sequence"),double(SettingsSequence));
    if(!bRoofInspectionOnly)
    {
        Json->SetStringField(TEXT("warehouseId"),ActiveWarehouseId);
        Json->SetBoolField(TEXT("sceneBindings"),UsesGHSScene() || MPRRackInventory.IsValid());
        Json->SetBoolField(TEXT("inventoryMode"),true);
    }
    Json->SetBoolField(TEXT("roofClosed"),R && R->IsRoofClosed());Json->SetBoolField(TEXT("roofOpening"),R && R->IsOpening());
    Json->SetBoolField(TEXT("roofClosing"),R && R->IsClosing());
    FString Text;FJsonSerializer::Serialize(Json,TJsonWriterFactory<>::Create(&Text));return Text;
}
void UGHSTwinHUDWidget::PushSceneControls(const FString& Notice,bool bForce)
{
    if(!Panel || !bBrowserReady || (!bBrowserActive && !bForce)) return;
    const FString State=GetSceneControlsState();
    if(!bForce && Notice.IsEmpty() && State==LastSceneControls) return;
    LastSceneControls=State;FString Json=State;
    if(!Notice.IsEmpty())
    {
        TSharedPtr<FJsonObject> Object;FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(State),Object);
        Object->SetStringField(TEXT("notice"),Notice);Json.Empty();FJsonSerializer::Serialize(Object.ToSharedRef(),TJsonWriterFactory<>::Create(&Json));
    }
    Panel->Evaluate(TEXT("window.twinSceneControls && window.twinSceneControls(")+Json+TEXT(");"));
}
void UGHSTwinHUDWidget::ApplySceneLayers()
{
    if (MPRRackInventory)
    {
        MPRRackInventory->SetVisible(bRacks);
        MPRFloorInventory->SetVisible(bRacks);
        if (!bRacks && !SelectedId.IsEmpty()) ClearSelection();
    }
    if(!UsesGHSScene()) return;
    SceneData.ApplyLayers(bEquipment,bRacks);
    if(auto* PC=Cast<AGHSWarehousePlayerController>(GetOwningPlayer());PC && PC->StorageCapacity) PC->StorageCapacity->SetStorageVisible(bRacks);
    if(!SelectedId.IsEmpty() && !SceneData.IsObjectVisible(SelectedId)) ClearSelection();
    POICadence.Invalidate();
}
bool UGHSTwinHUDWidget::RevealForNavigation(const FString& Id)
{
    FVector Location,Extent;if(!SceneData.Resolve(Id,Location,Extent)) return false;
    const bool bStorage=SceneData.IsStorageObject(Id);
    bool bChanged=false;
    if(bStorage && !bRacks) {bRacks=true;bChanged=true;}
    if(!bStorage && !bEquipment) {bEquipment=true;bChanged=true;}
    if(bChanged) {ApplySceneLayers();PushSceneControls(bStorage?TEXT("已显示货架与货物"):TEXT("已显示作业设备"));}
    return SceneData.IsObjectVisible(Id);
}
void UGHSTwinHUDWidget::PushSnapshot(bool bExplicitSelection,bool bForce)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(GHSTwinHUD_PushSnapshot);
    if(!Panel || !bBrowserReady || (!bBrowserActive && !bExplicitSelection && !bForce)) return;
    FString Json;
    if(!UsesGHSScene())
    {
        if(bForce || bExplicitSelection)
            Panel->Evaluate(FString(bExplicitSelection?TEXT("window.twinSelect && window.twinSelect("):TEXT("window.twinReceive && window.twinReceive("))+GetSnapshot()+TEXT(");"));
        return;
    }
    if(SceneData.BuildSnapshotIfChanged(SelectedId,Json,bForce || bExplicitSelection))
        Panel->Evaluate(FString(bExplicitSelection?TEXT("window.twinSelect && window.twinSelect("):TEXT("window.twinReceive && window.twinReceive("))+Json+TEXT(");"));
}
void UGHSTwinHUDWidget::TogglePanel()
{
    bPanelCollapsed=!bPanelCollapsed;
    POICadence.Invalidate();
    if(!bPanelCollapsed) UpdateBrowserVisibility();
}
void UGHSTwinHUDWidget::UpdateBrowserVisibility(bool bInitialize)
{
    const bool bActive=GHSTwinHUDPerformance::ShouldRefreshBrowser(bPanelCollapsed,PanelVisibilityProgress);
    if(!Panel || !bBrowserReady) { bBrowserActive=bActive;return; }
    if(bActive==bBrowserActive && !bInitialize) return;
    bBrowserActive=bActive;
    if(!bActive)
    {
        // On first load the next snapshot identifies which hidden page needs data.
        Panel->Evaluate(bInitialize ? TEXT("window.twinSetVisibility && window.twinSetVisibility(false,true);")
                                   : TEXT("window.twinSetVisibility && window.twinSetVisibility(false);"));
        if(!bInitialize) return;
    }
    PushSnapshot(false,true);
    PushSceneControls(TEXT(""),true);
    if(bActive) Panel->Evaluate(TEXT("window.twinSetVisibility && window.twinSetVisibility(true);"));
}
void UGHSTwinHUDWidget::UpdateBrowserViewport(bool bForce)
{
    if(!Panel || !bBrowserReady) return;
    const FVector2D Size=GetPanelVisualSize();
    if(Size.X<=0 || Size.Y<=0 || (!bForce && Size.Equals(LastBrowserViewport,.01))) return;
    LastBrowserViewport=Size;
    // CEF has its own OS-DPI-sized CSS viewport. Give the page its design size
    // so its type, hit targets and responsive breakpoints match the native HUD.
    Panel->Evaluate(FString::Printf(TEXT("window.twinSetViewport && window.twinSetViewport(%.6f,%.6f);"),Size.X,Size.Y));
}
FVector2D UGHSTwinHUDWidget::GetPanelVisualPosition() const
{
    return PanelSlot && Panel?PanelSlot->GetPosition()+Panel->GetRenderTransform().Translation:PanelMotion.LayoutFor(ViewSize).PanelPosition;
}
FVector2D UGHSTwinHUDWidget::GetPanelVisualSize() const
{
    return PanelSlot?PanelSlot->GetSize():PanelMotion.LayoutFor(ViewSize).PanelSize;
}
FVector2D UGHSTwinHUDWidget::GetSceneControlsPosition() const
{
    return PanelMotion.SceneControlsPosition(ViewSize);
}
FVector2D UGHSTwinHUDWidget::GetSceneSearchPosition() const
{
    return SearchSlot?SearchSlot->GetPosition():PanelMotion.SceneSearchPosition(ViewSize);
}
FVector2D UGHSTwinHUDWidget::GetSceneSearchSize() const
{
    return SearchSlot?SearchSlot->GetSize():FVector2D::ZeroVector;
}
bool UGHSTwinHUDWidget::IsSceneSearchVisible() const
{
    return SearchBox && SearchBox->GetVisibility()==ESlateVisibility::Visible;
}
float UGHSTwinHUDWidget::GetPanelOpacity() const { return Panel?Panel->GetRenderOpacity():1.f; }
bool UGHSTwinHUDWidget::IsScenePoint(FVector2D Position) const
{
    if(bInitialLayoutPending) return false;
    Position=Viewport.ToLogical(Position);
    if(bRoofInspectionOnly) return Layout.IsScenePoint(Position) && !Inside(Position,ViewSize-FVector2D(72,198),FVector2D(52,174));
    if(IsReplayActive() && ReplayOverlaySlot && Inside(Position,ReplayOverlaySlot->GetPosition(),ReplayOverlaySlot->GetSize())) return false;
    if(IsReplayActive() && Inside(Position,ReplayRoutePosition(Layout),ReplayRouteSize)) return false;
    if(auto* Replay=ReplaySession();Replay && Replay->IsExitPending()) return false;
    if(!Inside(Position,FVector2D(0,Layout.HeaderHeight),FVector2D(ViewSize.X,ViewSize.Y-Layout.HeaderHeight))) return false;
    if(IsSceneSearchVisible() && Inside(Position,GetSceneSearchPosition(),GetSceneSearchSize())) return false;
    if(bSearchOpen && !bSearchIsRemote && IsSceneSearchVisible() && Inside(Position,SearchLayout().Position,SearchLayout().Size)) return false;
    if(bWarehouseMenuOpen && Inside(Position,FGHSTwinHeaderLayout::Calculate(ViewSize.X).RegionMenuPosition(),WarehouseMenuSize)) return false;
    if(FGHSTwinHeaderLayout::Calculate(ViewSize.X).IsRegionButton(Position)) return false;
    // Input follows the visible moving panel, not the area it occupied when open.
    return PanelVisibilityProgress<=0 || !Inside(Position,GetPanelVisualPosition(),GetPanelVisualSize());
}
void UGHSTwinHUDWidget::Navigate(const FString& Page)
{
    auto Object=MakeShared<FJsonObject>();Object->SetStringField(TEXT("action"),TEXT("navigate"));Object->SetStringField(TEXT("page"),Page);
    FString Intent;FJsonSerializer::Serialize(Object,TJsonWriterFactory<>::Create(&Intent));if(GuardReplayOperation(Intent)) return;
    SetSearchOpen(false); bWarehouseMenuOpen=false;
    static const TSet<FString> Allowed{TEXT("overview"),TEXT("inventory"),TEXT("orders"),TEXT("devices"),TEXT("alerts"),TEXT("trace"),TEXT("scene"),TEXT("settings")};
    if(Allowed.Contains(Page) && Panel) Panel->Evaluate(FString::Printf(TEXT("window.twinNavigate && window.twinNavigate('%s');"),*Page));
}
void UGHSTwinHUDWidget::SearchCommitted(const FText& Text,ETextCommit::Type Method)
{
    if(Method!=ETextCommit::OnEnter || (SearchBox && SearchBox->IsComposing())) return;
    const FString Query=Text.ToString().Left(128);const bool bChanged=Query!=SearchQuery;
    SearchQuery=Query;bSearchPending=false;RefreshSearch(bChanged?0:INDEX_NONE);
    if(SearchResults.IsValidIndex(SearchIndex)) SelectSearchResult(SearchResults[SearchIndex].Id);
}
void UGHSTwinHUDWidget::SearchChanged(const FText& Text)
{ PendingSearchText=Text.ToString().Left(128); bSearchPending=!bStreamSearchApplying; }
void UGHSTwinHUDWidget::SetSearchOpen(bool bOpen)
{
    if(!UsesGHSScene()) return;
    bSearchOpen=bOpen;bSearchStateDirty=true;if(!bStreamSearchApplying) {SearchRequestId=0;SearchClientId.Empty();}
    if(bOpen) {bSearchIsRemote=bStreamSearchApplying;bWarehouseMenuOpen=false;RefreshSearch();}
    PushSearchState(true);
}
FGHSTwinSearchLayout UGHSTwinHUDWidget::SearchLayout() const
{
    if(SearchQuery.TrimStartAndEnd().IsEmpty()) return {};
    const auto Expanded=PanelMotion.LayoutFor(ViewSize);
    return FGHSTwinSearchLayout::Calculate(GetSceneSearchPosition(),GetSceneSearchSize(),Expanded.ScenePosition.Y+Expanded.SceneSize.Y,SearchResults.Num());
}
void UGHSTwinHUDWidget::RefreshSearch(int32 Offset)
{
    const FString PreviousId=Offset==INDEX_NONE && SearchResults.IsValidIndex(SearchIndex)?SearchResults[SearchIndex].Id:FString();
    if(Offset!=INDEX_NONE) {SearchOffset=FMath::Max(0,Offset);SearchFirstVisible=0;}
    SearchResults=SceneData.Search(SearchQuery,50,&SearchTotal,SearchOffset);SearchRevision=SceneData.GetRevision();
    bSearchStateDirty=true;
    SearchIndex=SearchResults.IndexOfByPredicate([&](const FGHSTwinSearchResult& R){return R.Id==PreviousId;});
    if(SearchIndex==INDEX_NONE && !SearchResults.IsEmpty()) SearchIndex=0;
    SearchFirstVisible=FGHSTwinSearchLayout::WindowStart(SearchIndex,SearchFirstVisible,SearchLayout().VisibleRows,SearchResults.Num());
}
void UGHSTwinHUDWidget::MoveSearchSelection(int32 Delta)
{
    if(SearchTotal<=0) return;
    const int32 Global=FGHSTwinSearchLayout::MoveIndex(SearchOffset+FMath::Max(0,SearchIndex),Delta,SearchTotal);
    const int32 Page=Global/50*50;if(Page!=SearchOffset) RefreshSearch(Page);
    SearchIndex=Global-SearchOffset;
    SearchFirstVisible=FGHSTwinSearchLayout::WindowStart(SearchIndex,SearchFirstVisible,SearchLayout().VisibleRows,SearchResults.Num());
    PushSearchState(true);
}
bool UGHSTwinHUDWidget::HandleSearchWheel(FVector2D Position,double Delta)
{
    Position=Viewport.ToLogical(Position);
    if(!bSearchOpen || bSearchIsRemote || !IsSceneSearchVisible() || !Inside(Position,SearchLayout().Position,SearchLayout().Size)) return false;
    if(FMath::IsFinite(Delta) && !FMath::IsNearlyZero(Delta)) MoveSearchSelection(Delta>0?-3:3);
    return true;
}
bool UGHSTwinHUDWidget::HandleSearchKey(FKey Key)
{
    if(!bSearchOpen || bSearchIsRemote || (SearchBox && SearchBox->IsComposing())) return false;
    if(Key==EKeys::Escape) {SetSearchOpen(false);return true;}
    if(Key==EKeys::Up || Key==EKeys::Down)
    {
        MoveSearchSelection(Key==EKeys::Up?-1:1);return true;
    }
    return false;
}
bool UGHSTwinHUDWidget::SelectSearchResult(const FString& Id)
{
    if(!UsesGHSScene()) return false;
    if(!SceneData.MatchesSearch(SearchQuery,Id)) return false;
    if(!SelectObject(Id)) {RefreshSearch();PushSearchState(true);return false;}
    SetSearchOpen(false);return true;
}
FString UGHSTwinHUDWidget::GetSearchState(bool bGeometryOnly) const
{
    const auto Root=MakeShared<FJsonObject>();Root->SetStringField(TEXT("type"),TEXT("ghs.sceneSearch"));
    Root->SetBoolField(TEXT("visible"),IsSceneSearchVisible());
    const auto View=MakeShared<FJsonObject>();View->SetNumberField(TEXT("width"),ViewSize.X);View->SetNumberField(TEXT("height"),ViewSize.Y);Root->SetObjectField(TEXT("viewport"),View);
    const auto Rect=MakeShared<FJsonObject>();const FVector2D At=GetSceneSearchPosition(),Size=GetSceneSearchSize();
    Rect->SetNumberField(TEXT("x"),At.X);Rect->SetNumberField(TEXT("y"),At.Y);Rect->SetNumberField(TEXT("width"),Size.X);Rect->SetNumberField(TEXT("height"),Size.Y);Root->SetObjectField(TEXT("rect"),Rect);
    if(!bGeometryOnly)
    {
    Root->SetStringField(TEXT("clientId"),SearchClientId);Root->SetNumberField(TEXT("requestId"),SearchRequestId);Root->SetBoolField(TEXT("open"),bSearchOpen);
    Root->SetStringField(TEXT("query"),SearchQuery);Root->SetNumberField(TEXT("selectedIndex"),SearchIndex==INDEX_NONE?INDEX_NONE:SearchOffset+SearchIndex);Root->SetNumberField(TEXT("total"),SearchTotal);
    Root->SetNumberField(TEXT("offset"),SearchOffset);Root->SetBoolField(TEXT("hasMore"),SearchOffset+SearchResults.Num()<SearchTotal);
    TArray<TSharedPtr<FJsonValue>> Rows;
    for(const auto& R:SearchResults)
    {
        const auto Row=MakeShared<FJsonObject>();Row->SetStringField(TEXT("id"),R.Id);Row->SetStringField(TEXT("title"),R.Title);
        Row->SetStringField(TEXT("type"),R.Type);Row->SetStringField(TEXT("location"),R.Location);Row->SetStringField(TEXT("status"),R.Status);
        Rows.Add(MakeShared<FJsonValueObject>(Row));
    }
    Root->SetArrayField(TEXT("results"),Rows);
    }
    FString Json;FJsonSerializer::Serialize(Root,TJsonWriterFactory<TCHAR,TCondensedJsonPrintPolicy<TCHAR>>::Create(&Json));return Json;
}
void UGHSTwinHUDWidget::PushSearchState(bool bForce)
{
    if(!bStreamSearchReady) return;
    const FVector2D At=GetSceneSearchPosition(),Size=GetSceneSearchSize();const bool bVisible=IsSceneSearchVisible();
    if(!bForce && !bSearchStateDirty && At.Equals(LastSearchPosition,.01) && Size.Equals(LastSearchSize,.01) && ViewSize.Equals(LastSearchViewport,.01) && bVisible==bLastSearchVisible) return;
    const bool bGeometryOnly=!bForce && !bSearchStateDirty;
    LastSearchPosition=At;LastSearchSize=Size;LastSearchViewport=ViewSize;bLastSearchVisible=bVisible;bSearchStateDirty=false;
    const FString State=GetSearchState(bGeometryOnly);if(!bForce && State==LastSearchState) return;
    LastSearchState=State;if(auto* PC=Cast<AGHSWarehousePlayerController>(GetOwningPlayer())) PC->SendSearchResponse(State);
}
void UGHSTwinHUDWidget::HandleStreamSearch(const FString& Json)
{
    if(!UsesGHSScene()) return;
    if(Json.Len()>4096) return;
    // The UE 5.4 browser frontend can reserve UTF-8-sized space while writing
    // UTF-16 code units. Chinese payloads consequently arrive with raw NUL
    // padding; remove only that transport suffix, preserving the JSON text.
    int32 PayloadLength=Json.Len();
    for(int32 I=0;I<Json.Len();++I) if(Json[I]==TCHAR(0)) {PayloadLength=I;break;}
    const FString Payload=Json.Left(PayloadLength);
    TSharedPtr<FJsonObject> Object;if(!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Payload),Object) || !Object) return;
    FString Type,Action;Object->TryGetStringField(TEXT("type"),Type);Object->TryGetStringField(TEXT("action"),Action);
    if(Type!=TEXT("ghs.sceneSearch")) return;
    static const TSet<FString> Allowed{TEXT("ready"),TEXT("open"),TEXT("query"),TEXT("select"),TEXT("close")};if(!Allowed.Contains(Action)) return;
    TGuardValue<bool> Applying(bStreamSearchApplying,true);
    bStreamSearchReady=true;SearchRequestId=0;Object->TryGetNumberField(TEXT("requestId"),SearchRequestId);
    SearchClientId.Empty();Object->TryGetStringField(TEXT("clientId"),SearchClientId);SearchClientId=SearchClientId.Left(128);
    if(!FMath::IsFinite(SearchRequestId)) SearchRequestId=0;
    if(auto* PC=Cast<AGHSWarehousePlayerController>(GetOwningPlayer())) PC->CancelCameraDrag();
    auto ApplyQuery=[&](int32 Offset=0)
    {
        FString Query;if(!Object->TryGetStringField(TEXT("query"),Query)) return false;
        SearchQuery=Query.Left(128);bSearchIsRemote=true;
        if(SearchBox) SearchBox->SetText(SearchQuery);bSearchPending=false;RefreshSearch(Offset);return true;
    };
    if(Action==TEXT("ready")) {ApplyQuery();bSearchOpen=false;}
    else if(Action==TEXT("open")) {ApplyQuery();SetSearchOpen(true);}
    else if(Action==TEXT("close")) {ApplyQuery();SetSearchOpen(false);}
    else if(Action==TEXT("query"))
    {
        double Offset=0;Object->TryGetNumberField(TEXT("offset"),Offset);
        if(!FMath::IsFinite(Offset) || Offset<0 || Offset>MAX_int32) return;
        if(!ApplyQuery(int32(Offset))) return;bSearchOpen=true;bWarehouseMenuOpen=false;
    }
    else if(Action==TEXT("select"))
    {
        // Shared streams can interleave independent browser searches. Revalidate
        // this caller's committed query against current geometry before picking.
        ApplyQuery();FString Id;if(Object->TryGetStringField(TEXT("id"),Id)) SelectSearchResult(Id);
    }
    PushSearchState(true);
}
void UGHSTwinHUDWidget::ShowDevicePreview(const FString& Id, const FString& Type)
{
    static const TSet<FString> Models = {TEXT("agv"), TEXT("charger"), TEXT("forklift"), TEXT("stacker"), TEXT("truck")};
    auto* HostViewport = GetWorld() ? GetWorld()->GetGameViewport() : nullptr;
    FVector Position;
    if (!HostViewport || DevicePreviewLayer || !Models.Contains(Type) || !SceneData.ResolvePoint(Id, Position)) return;
    DevicePreviewBrowser = NewObject<UGHSTwinBrowser>(this);
    DevicePreviewBrowser->Document = FString::Printf(TEXT("device-preview.html?type=%s&id=%s"), *Type, *FGenericPlatformHttp::UrlEncode(Id));
    DevicePreviewBrowser->bTransparent = true;
    DevicePreviewLayer = DevicePreviewBrowser->TakeWidget();
    DevicePreviewBrowser->Bind(this);
    BeforeDevicePreviewFocus = FSlateApplication::Get().GetKeyboardFocusedWidget();
    DevicePreviewViewport = HostViewport;
    HostViewport->AddViewportWidgetContent(DevicePreviewLayer.ToSharedRef(), 52);
    FSlateApplication::Get().SetKeyboardFocus(DevicePreviewLayer, EFocusCause::SetDirectly);
}

void UGHSTwinHUDWidget::CloseDevicePreview()
{
    if (!DevicePreviewLayer) return;
    if (auto* HostViewport = DevicePreviewViewport.Get()) HostViewport->RemoveViewportWidgetContent(DevicePreviewLayer.ToSharedRef());
    if (FSlateApplication::IsInitialized())
        if (auto Focus = BeforeDevicePreviewFocus.Pin()) FSlateApplication::Get().SetKeyboardFocus(Focus, EFocusCause::SetDirectly);
    DevicePreviewLayer.Reset();
    BeforeDevicePreviewFocus.Reset();
    DevicePreviewViewport.Reset();
    DevicePreviewBrowser = nullptr;
}

void UGHSTwinHUDWidget::Command(const FString& Json)
{
    TSharedPtr<FJsonObject> Object;
    if(Json.Len()>16384 || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json),Object) || !Object) return;
    FString Action,Id; Object->TryGetStringField(TEXT("action"),Action); Object->TryGetStringField(TEXT("id"),Id);
    if(bRoofInspectionOnly)
    {
        if(auto* PC=Cast<AGHSWarehousePlayerController>(GetOwningPlayer())) PC->CancelCameraDrag();
        if(Action==TEXT("overview")) Overview();
        else if(Action==TEXT("openWarehouse")) OpenWarehouse();
        else if(Action==TEXT("zoomIn") || Action==TEXT("zoomOut"))
            if(auto* Cam=Cast<AGHSWarehouseCameraPawn>(GetOwningPlayerPawn())) Cam->ZoomSteps(Action==TEXT("zoomIn")?1:-1);
        return;
    }
    if(Action==TEXT("devicePreviewClose")) { CloseDevicePreview(); return; }
    if(Action==TEXT("traceActionPanel"))
    {
        bool bWide=false;
        if(Object->TryGetBoolField(TEXT("wide"),bWide) && PanelMotion.bWide!=bWide)
        {
            PanelMotion.bWide=bWide;
            bPanelWidthChanged=true;
        }
        return;
    }
    if(Action==TEXT("inventoryApi"))
    {
        if(InventoryApi) InventoryApi->Request(*Object);
        return;
    }
    if(Action.StartsWith(TEXT("replay"))) {if(UsesGHSScene()) HandleReplayCommand(Action,Object);return;}
    if(IsReplayActive() && Action!=TEXT("report") && Action!=TEXT("ready") && Action!=TEXT("zoomIn") && Action!=TEXT("zoomOut") && Action!=TEXT("clear"))
        if(GuardReplayOperation(Json)) return;
    double Sequence=0;if(Object->TryGetNumberField(TEXT("sequence"),Sequence) && FMath::IsFinite(Sequence)) SettingsSequence=FMath::Max(SettingsSequence,int64(Sequence));
    if(Action!=TEXT("report") && Action!=TEXT("ready")) if(auto* PC=Cast<AGHSWarehousePlayerController>(GetOwningPlayer())) PC->CancelCameraDrag();
    if(Action==TEXT("devicePreviewOpen"))
    {
        FString Type;
        if (Object->TryGetStringField(TEXT("type"), Type)) ShowDevicePreview(Id, Type);
        return;
    }
    if(Action==TEXT("returnWarehouseSelection"))
    {
        if(auto* Portal=Cast<AGHSGlobePlayerController>(GetOwningPlayer())) Portal->Command(TEXT("{\"action\":\"back\"}"));
        else UGameplayStatics::OpenLevel(this,TEXT("/Game/Maps/GHS_WarehousePortal"),true,TEXT("WarehouseSelection"));
    }
    else if(Action==TEXT("ready"))
    {
        bBrowserReady=true;
        UpdateBrowserViewport(true);
        if(Panel) Panel->Evaluate(bDiagnostics?TEXT("window.twinSetDiagnostics && window.twinSetDiagnostics(true);"):TEXT("window.twinSetDiagnostics && window.twinSetDiagnostics(false);"));
        UpdateBrowserVisibility(true);
        UE_LOG(LogTemp,Display,TEXT("GHS_TWIN_BROWSER_READY"));
    }
    else if(Action==TEXT("openWarehouse")) OpenWarehouse();
    else if(Action==TEXT("select")) {bool bFocus=true;Object->TryGetBoolField(TEXT("focusSelection"),bFocus);SelectObject(Id,bFocus);}
    else if(Action==TEXT("focus")) Focus(Id);
    else if(Action==TEXT("clear")) ClearSelection();
    else if(Action==TEXT("navigate")) {SetSearchOpen(false);bWarehouseMenuOpen=false;}
    else if(Action==TEXT("overview")) Overview();
    else if(Action==TEXT("viewMode"))
    {
        FString Value;
        if(!Object->TryGetStringField(TEXT("value"),Value) || (Value!=TEXT("2d") && Value!=TEXT("3d"))) return;
        const bool bPlan=Value==TEXT("2d");
        auto* Cam=Cast<AGHSWarehouseCameraPawn>(GetOwningPlayerPawn());
        if(Cam && bPlan!=Cam->IsPlanView())
        {
            auto* R=Roof();
            const auto Destination=PanelMotion.LayoutFor(ViewSize,bPanelCollapsed);
            Cam->SetPlanView(bPlan,R?R->GetRoofWorldBounds():FBox(ForceInit),ViewSize,Destination.ScenePosition,Destination.SceneSize);
            if(Cam->IsPlanView()==bPlan)
            {
                if(bPlan)
                {
                    bRestoreRoofAfterPlan=R && (R->IsRoofClosed() || R->IsClosing());
                    if(bRestoreRoofAfterPlan) R->OpenRoof(true);
                }
                else
                {
                    if(bRestoreRoofAfterPlan && R && R->IsBuildingVisible()) R->RestoreRoof();
                    bRestoreRoofAfterPlan=false;
                }
                DeviceHover={};LastHoverPointer.Reset();POICadence.Invalidate();
            }
        }
        PushSceneControls(TEXT(""),true);
    }
    else if(Action==TEXT("zoomIn") || Action==TEXT("zoomOut"))
    { if(auto* Cam=Cast<AGHSWarehouseCameraPawn>(GetOwningPlayerPawn())) Cam->ZoomSteps(Action==TEXT("zoomIn")?1:-1); }
    else if(Action==TEXT("layers"))
    {
        PendingInteriorAction.Empty();PendingInteriorId.Empty();
        Object->TryGetBoolField(TEXT("equipment"),bEquipment);Object->TryGetBoolField(TEXT("racks"),bRacks);Object->TryGetBoolField(TEXT("pois"),bShowPOIs);
        bool bBuilding=true;if(auto* R=Roof()) {bBuilding=R->IsBuildingVisible();if(Object->TryGetBoolField(TEXT("building"),bBuilding)) R->SetBuildingVisible(bBuilding);}
        ApplySceneLayers();PushSceneControls();
    }
    else if(Action==TEXT("settingsReset"))
    {
        PendingInteriorAction.Empty();PendingInteriorId.Empty();bEquipment=bRacks=bShowPOIs=true;Density=TEXT("auto");
        if(auto* R=Roof()) R->SetBuildingVisible(true);
        ApplySceneLayers();PushSceneControls();
    }
    else if(Action==TEXT("poiDensity"))
    {
        FString Value;if(Object->TryGetStringField(TEXT("value"),Value) && (Value==TEXT("auto") || Value==TEXT("minimal") || Value==TEXT("all"))) Density=Value;
        POICadence.Invalidate();PushSceneControls();
    }
    else if(Action==TEXT("preset"))
    {
        FString Value; Object->TryGetStringField(TEXT("value"),Value);
        if(auto* Cam=Cast<AGHSWarehouseCameraPawn>(GetOwningPlayerPawn()))
        {
            if(Value==TEXT("top"))
            {
                PendingInteriorAction.Empty();PendingInteriorId.Empty();
                if(Cam->IsPlanView()) Cam->FrameOverview(ViewSize,Layout.ScenePosition,Layout.SceneSize);
                else
                {
                    const float Distance=FMath::Min(95000.f,float(Cam->OverviewDistance*ViewSize.X/FMath::Max(1.,Layout.SceneSize.X)));
                    Cam->TransitionToPose(Cam->OverviewCenter,Distance,FRotator(-78,Cam->OverviewYaw,0),ViewSize,Layout.ScenePosition+Layout.SceneSize*.5,true);
                }
            }
            else if(Value==TEXT("racks") || Value==TEXT("floor")) FocusRegion(Value);
            else Overview();
        }
    }
    else if(Action==TEXT("report") && bDiagnostics) { LastBrowserReport=Json; UE_LOG(LogTemp,Display,TEXT("GHS_TWIN_BROWSER_REPORT %s"),*Json); }
}
bool UGHSTwinHUDWidget::SelectObject(const FString& Id,bool bFocus)
{
    if(IsReplayActive())
    {
        auto Intent=MakeShared<FJsonObject>();Intent->SetStringField(TEXT("action"),TEXT("select"));Intent->SetStringField(TEXT("id"),Id);Intent->SetBoolField(TEXT("focusSelection"),bFocus);
        FString Json;FJsonSerializer::Serialize(Intent,TJsonWriterFactory<>::Create(&Json));GuardReplayOperation(Json,TEXT("定位设备"));return false;
    }
    if(Id.StartsWith(TEXT("RACK:"))) return false;
    FVector Location,Extent; if(!SceneData.Resolve(Id,Location,Extent)) return false;
    if(!RevealForNavigation(Id)) return false;
    if(!IsInteriorAvailable()) return QueueInteriorAction(TEXT("select"),Id,bFocus);
    SelectedId=Id; ActiveRegionId.Empty(); POICadence.Invalidate();
    if(bFocus) Focus(Id);
    PushSnapshot(true);
    return true;
}
void UGHSTwinHUDWidget::ClearSelection() { PendingInteriorAction.Empty(); PendingInteriorId.Empty(); SelectedId.Empty(); SceneData.ClearMaterialSelection(); ActiveRegionId.Empty(); POICadence.Invalidate(); bSelectedScreenBoundsValid=false; PushSnapshot(); if(Panel) Panel->Evaluate(TEXT("window.twinClearSelection && window.twinClearSelection();")); }
UGHSWarehouseRoofComponent* UGHSTwinHUDWidget::Roof() const
{
    const auto* PC=Cast<AGHSWarehousePlayerController>(GetOwningPlayer());
    return PC?PC->WarehouseRoof.Get():nullptr;
}
bool UGHSTwinHUDWidget::IsInteriorAvailable() const
{ const auto* R=Roof(); return !R || R->IsInteriorAvailable(); }
bool UGHSTwinHUDWidget::OpenWarehouse()
{ return BeginWarehouseOpen(false); }
bool UGHSTwinHUDWidget::BeginWarehouseOpen(bool bFast)
{
    auto* R=Roof();
    if(!R) return false;
    const bool bAlreadyOpening=R->IsOpening();
    if(!R->OpenRoof(bFast)) return false;
    if(R->IsInteriorAvailable()) return true;
    // A repeated manual request or fast upgrade must retain the queued target.
    if(!bAlreadyOpening) ClearSelection();
    SetSearchOpen(false); bWarehouseMenuOpen=false;
    VisibleLabels.Reset(); PreviousVisibleLabels.Reset(); PreviousPositions.Reset(); LabelAges.Reset();
    POICadence.Invalidate(); PushSceneControls(); return true;
}
bool UGHSTwinHUDWidget::QueueInteriorAction(const FString& Action,const FString& Id,bool bFocus)
{
    if(!BeginWarehouseOpen(true)) return false;
    PendingInteriorAction=Action; PendingInteriorId=Id; bPendingInteriorFocus=bFocus;
    // Keep the current view still until the full roof is gone. Latest request wins.
    if(auto* Cam=Cast<AGHSWarehouseCameraPawn>(GetOwningPlayerPawn())) Cam->FreezeCurrentPose();
    return true;
}
void UGHSTwinHUDWidget::UpdateWarehousePOI()
{
    bWarehousePOIVisible=false; bWarehousePOIHovered=false;
    auto* R=Roof(); auto* PC=GetOwningPlayer();
    if(!bShowPOIs || !R || !R->IsBuildingVisible() || !R->HasRoof() ||
        (!R->IsRoofClosed() && !R->IsOpening()) || RoofHUDMotion.WarehouseOpacity()<=0.f || !PC) return;
    FVector2D Anchor;
    if(!PC->ProjectWorldLocationToScreen(R->GetPOIWorldLocation(),Anchor,false)) return;
    Anchor=Viewport.ToLogical(Anchor);
    if(!Layout.IsScenePoint(Anchor)) return;
    const FVector2D Size=WarehousePOISize;
    FVector2D At=Anchor-FVector2D(Size.X*.5,108);
    At.X=FMath::Clamp(At.X,Layout.ScenePosition.X+12,FMath::Max(Layout.ScenePosition.X+12,Layout.ScenePosition.X+Layout.SceneSize.X-Size.X-12));
    At.Y=FMath::Max(At.Y,bRoofInspectionOnly?12.:Layout.HeaderHeight+112.);
    if(!Layout.IsScenePoint(At+Size)) return;
    if(IsSceneSearchVisible() && At.X<GetSceneSearchPosition().X+GetSceneSearchSize().X && At.X+Size.X>GetSceneSearchPosition().X && At.Y<GetSceneSearchPosition().Y+GetSceneSearchSize().Y) return;
    WarehousePOIPosition=At; WarehousePOIAnchor=Anchor; bWarehousePOIVisible=true;
    FVector2D CursorPosition;
    bWarehousePOIHovered=R->IsRoofClosed() && PC->GetMousePosition(CursorPosition.X,CursorPosition.Y) && Inside(Viewport.ToLogical(CursorPosition),At,Size);
}
bool UGHSTwinHUDWidget::ShouldDrawWarehousePOI() const
{
    const auto* R=Roof();
    return bWarehousePOIVisible && bShowPOIs && R && R->IsBuildingVisible() &&
        (R->IsRoofClosed() || R->IsOpening()) && RoofHUDMotion.WarehouseOpacity()>0.f;
}
void UGHSTwinHUDWidget::Overview()
{
    SetSearchOpen(false); bWarehouseMenuOpen=false;
    ClearSelection();
    auto* Cam=Cast<AGHSWarehouseCameraPawn>(GetOwningPlayerPawn());
    if(auto* R=Roof(); R && (!Cam || !Cam->IsPlanView())) {R->SetBuildingVisible(true);R->RestoreRoof(!bInitialViewPending);}
    PushSceneControls();
    VisibleLabels.Reset(); PreviousVisibleLabels.Reset(); PreviousPositions.Reset(); LabelAges.Reset();
    bWarehousePOIVisible=false;
    POICadence.Invalidate();
    if(Cam)
    {
        const auto Destination=bRoofInspectionOnly?FGHSTwinLayout::RoofInspection(ViewSize):PanelMotion.LayoutFor(ViewSize,bPanelCollapsed);
        Cam->FrameOverview(ViewSize,Destination.ScenePosition,Destination.SceneSize,bInitialViewPending?0.f:.85f);
    }
}
void UGHSTwinHUDWidget::Focus(const FString& Id)
{
    if(IsReplayActive()) {auto Intent=MakeShared<FJsonObject>();Intent->SetStringField(TEXT("action"),TEXT("focus"));Intent->SetStringField(TEXT("id"),Id);FString Json;FJsonSerializer::Serialize(Intent,TJsonWriterFactory<>::Create(&Json));GuardReplayOperation(Json);return;}
    FVector Location,Extent; if(!SceneData.Resolve(Id,Location,Extent)) return;
    if(!RevealForNavigation(Id)) return;
    if(!IsInteriorAvailable()) {QueueInteriorAction(TEXT("focus"),Id);return;}
    if(auto* PC=Cast<AGHSWarehousePlayerController>(GetOwningPlayer())) PC->CancelCameraDrag();
    if(auto* Cam=Cast<AGHSWarehouseCameraPawn>(GetOwningPlayerPawn()))
    {
        FRotator Rotation=Cam->GetActorRotation(); Rotation.Pitch=-40;
        // Charging bays are best inspected from above, avoiding the tall charger backs.
        if(Id.StartsWith(TEXT("AGV-")) || Id.StartsWith(TEXT("CH-"))) Rotation.Pitch=ViewSize.X<900?-78:-65;
        const double Pitch=FMath::DegreesToRadians(-Rotation.Pitch);
        const float Distance=FMath::Clamp(float(FMath::Max(Extent.GetMax()*7,(Location.Z+550)/FMath::Sin(Pitch))),1600.f,18000.f);
        const auto Destination=PanelMotion.LayoutFor(ViewSize,bPanelCollapsed);
        Cam->FocusOnTarget(Location,Distance,Rotation,ViewSize,Destination.ScenePosition+Destination.SceneSize*.5);
    }
}
void UGHSTwinHUDWidget::FocusRegion(const FString& Region)
{
    if(IsReplayActive()) {auto Intent=MakeShared<FJsonObject>();Intent->SetStringField(TEXT("action"),TEXT("preset"));Intent->SetStringField(TEXT("value"),Region);FString Json;FJsonSerializer::Serialize(Intent,TJsonWriterFactory<>::Create(&Json));GuardReplayOperation(Json);return;}
    if(!UsesGHSScene()) return;
    FVector Center,Extent; if(!SceneData.RegionBounds(Region,Center,Extent)) return;
    if(!bRacks) {bRacks=true;ApplySceneLayers();PushSceneControls(TEXT("已显示货架与货物"));}
    if(!IsInteriorAvailable()) {QueueInteriorAction(TEXT("region"),Region);return;}
    if(auto* PC=Cast<AGHSWarehousePlayerController>(GetOwningPlayer())) PC->CancelCameraDrag();
    if(auto* Cam=Cast<AGHSWarehouseCameraPawn>(GetOwningPlayerPawn()))
    {
        ClearSelection(); ActiveRegionId=TEXT("REGION:")+Region; POICadence.Invalidate();
        const double Tan=FMath::Tan(FMath::DegreesToRadians(Cam->WarehouseCamera->FieldOfView*.5));
        const double Fill=FMath::Clamp(FMath::Min(Layout.SceneSize.X/ViewSize.X,Layout.SceneSize.Y/ViewSize.X),.12,1.);
        const float Distance=FMath::Clamp(float(Extent.Size()/(Tan*Fill)*1.12),5000.f,95000.f);
        Cam->FocusOnTarget(Center,Distance,FRotator(-58,Cam->OverviewYaw,0),ViewSize,Layout.ScenePosition+Layout.SceneSize*.5,.95f);
    }
}
bool UGHSTwinHUDWidget::HandleChromeClick(FVector2D Position)
{
    if(bInitialLayoutPending) return false;
    if(auto* Replay=ReplaySession();Replay && Replay->IsExitPending()) return true;
    Position=Viewport.ToLogical(Position);
    if(DeviceHover.Motion.IsInteractive() && !IsReplayActive() && IsInteriorAvailable() && Inside(Position,DeviceHover.Card,DeviceHover.Size))
    {
        if(!HoveredDeviceLabel()) { DeviceHover={};return false; }
        const FVector2D Local=Position-DeviceHover.Card;
        const double ButtonWidth=(DeviceHover.Size.X-40.)*.5;
        const bool bDetails=Inside(Local,{15,100},{ButtonWidth,40});
        const bool bLocate=Inside(Local,{25+ButtonWidth,100},{ButtonWidth,40});
        if(bDetails || bLocate)
        {
            const FString Id=DeviceHover.Id;
            DeviceHover={};
            if(bDetails) SelectObject(Id,false);
            else Focus(Id);
        }
        return true;
    }
    if(bRoofInspectionOnly)
    {
        const FVector2D At=ViewSize-FVector2D(72,198);
        for(int32 I=0;I<3;++I) if(Inside(Position,At+FVector2D(0,I*61),FVector2D(52,52)))
        {
            if(I==0) Overview();
            else if(auto* Cam=Cast<AGHSWarehouseCameraPawn>(GetOwningPlayerPawn())) Cam->ZoomSteps(I==1?1:-1);
            return true;
        }
        return false;
    }
    if(IsSceneSearchVisible() && bSearchOpen && !bSearchIsRemote && Inside(Position,SearchLayout().Position,SearchLayout().Size))
    {
        const int32 Row=SearchLayout().RowAt(Position),Index=Row==INDEX_NONE?INDEX_NONE:SearchFirstVisible+Row;
        if(SearchResults.IsValidIndex(Index)) SelectSearchResult(SearchResults[Index].Id);
        return true;
    }
    const auto Header=FGHSTwinHeaderLayout::Calculate(ViewSize.X);
    if(!Cast<AGHSGlobePlayerController>(GetOwningPlayer()) && Inside(Position,Header.ReturnButtonPosition,Header.ReturnButtonSize))
    {
        Command(TEXT("{\"action\":\"returnWarehouseSelection\"}"));return true;
    }
    if(UsesGHSScene() && FGHSTwinHeaderLayout::Calculate(ViewSize.X).IsRegionButton(Position))
    { bWarehouseMenuOpen=!bWarehouseMenuOpen;SetSearchOpen(false);return true; }
    if(bWarehouseMenuOpen)
    {
        const FVector2D Menu=FGHSTwinHeaderLayout::Calculate(ViewSize.X).RegionMenuPosition();
        bWarehouseMenuOpen=false;
        if(Inside(Position,Menu,WarehouseMenuSize))
        {
            const int32 Row=FMath::FloorToInt((Position.Y-Menu.Y-6)/40);
            if(Row==0) Command(TEXT("{\"action\":\"overview\"}"));
            if(Row==1 || Row==2) FocusRegion(Row==1?TEXT("racks"):TEXT("floor"));
            return true;
        }
    }
    if(bSearchOpen && !Inside(Position,GetSceneSearchPosition(),GetSceneSearchSize())) SetSearchOpen(false);
    if(auto* Replay=ReplaySession();Replay && Replay->IsReplaying())
    {
        const FVector2D Local=Position-ReplayRoutePosition(Layout);
        if(Inside(Local,FVector2D::ZeroVector,ReplayRouteSize))
        {
            for(int32 I=0;I<UE_ARRAY_COUNT(ReplayRouteButtons);++I)
            {
                const FVector2D B=ReplayRouteButtons[I];
                if(Inside(Local,{B.X,6},{B.Y,30})) { Replay->SetTrails(ReplayRouteModes[I]);PushReplayState();break; }
            }
            return true;
        }
    }
    if(FGHSTwinHeaderLayout::Calculate(ViewSize.X).IsPanelButton(Position))
    { TogglePanel(); return true; }
    return false;
}
bool UGHSTwinHUDWidget::PickMaterialOrDevice(FVector2D ScreenPosition,FString& OutId)
{
    if (!MPRRackInventory) return SceneData.Pick(GetOwningPlayer(),ScreenPosition,OutId);
    FVector Origin,Direction;
    if (!GetOwningPlayer()->DeprojectScreenPositionToWorld(ScreenPosition.X,ScreenPosition.Y,Origin,Direction)) return false;
    FMPRInventoryHit Hit;
    MPRRackInventory->PickRay(Origin,Direction,Hit);
    MPRFloorInventory->PickRay(Origin,Direction,Hit);
    if (!Hit.Selection) return false;
    OutId=Hit.Selection->GetStringField(TEXT("id"));
    SceneData.SetMaterialSelection(Hit.Selection,[this,Hit](FBox& Bounds)
    {
        return Hit.bFloor ? MPRFloorInventory->Resolve(Hit,Bounds) : MPRRackInventory->Resolve(Hit,Bounds);
    });
    return true;
}

bool UGHSTwinHUDWidget::HandleSceneClick(FVector2D Position)
{
    if(HandleChromeClick(Position)) return true;
    if(!IsScenePoint(Position)) return false;
    if(auto* Replay=ReplaySession();Replay && Replay->IsReplaying())
    {
        const FVector2D LogicalPosition=Viewport.ToLogical(Position);
        for(int32 I=VisibleLabels.Num()-1;I>=0;--I)
        {
            const FLabel& Label=Labels[VisibleLabels[I]];
            if(Inside(LogicalPosition,Label.Position,Label.Size))
            {Replay->Select(Label.Id);PushReplayState();return true;}
        }
        FVector Origin,Direction;FString Id;
        if(GetOwningPlayer()->DeprojectScreenPositionToWorld(Position.X,Position.Y,Origin,Direction) && Replay->Pick(Origin,Direction,Id)) Replay->Select(Id);
        else Replay->Select(TEXT(""));
        PushReplayState();return true;
    }
    const FVector2D LogicalPosition=Viewport.ToLogical(Position);
    if(!IsInteriorAvailable())
    {
        auto* R=Roof(); FVector Origin,Direction;
        if(R && R->IsRoofClosed() && ((bWarehousePOIVisible && Inside(LogicalPosition,WarehousePOIPosition,WarehousePOISize)) ||
            (GetOwningPlayer()->DeprojectScreenPositionToWorld(Position.X,Position.Y,Origin,Direction) && R->HitRoofRay(Origin,Direction)))) OpenWarehouse();
        // Bounds-based equipment picking must never run through an opaque or dissolving roof.
        return true;
    }
    if(!UsesGHSScene() && !MPRRackInventory) return true;
    for(int32 I=VisibleLabels.Num()-1; I>=0; --I) if(Inside(LogicalPosition,Labels[VisibleLabels[I]].Position,Labels[VisibleLabels[I]].Size))
    {
        const auto& Label=Labels[VisibleLabels[I]];
        if(Label.bRegion) { FocusRegion(Label.Id.Mid(7)); return true; }
        if(Label.bGroup)
        {
            if(Label.Id==TEXT("GROUP:rack")) Navigate(TEXT("inventory"));
            else if(Panel) Panel->Evaluate(FString::Printf(TEXT("window.twinFilterType && window.twinFilterType('%s');"),*Label.Id.Mid(6)));
            return true;
        }
        return SelectObject(Label.Id);
    }
    FString Id; if(PickMaterialOrDevice(Position,Id)) return SelectObject(Id);
    ClearSelection(); return true;
}
void UGHSTwinHUDWidget::NativeTick(const FGeometry& Geometry,float DeltaSeconds)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(GHSTwinHUD_Tick);
    Super::NativeTick(Geometry,DeltaSeconds);
    if (MPRFloorInventory) MPRFloorInventory->Tick(GetWorld());
    if (MPRRackInventory)
    {
        const auto* Camera=Cast<AGHSWarehouseCameraPawn>(GetOwningPlayerPawn());
        MPRRackInventory->SetPlanView(Camera && Camera->IsPlanView());
        MPRRackInventory->Tick(GetWorld());
    }
    // Wall time must continue while scene simulation is paused, and must never
    // inherit the viewer's or deployment server's local time zone.
    WarehouseClock.Refresh(FDateTime::UtcNow(),WarehouseTimeZone);
    const FVector2D AllocatedSize=Geometry.GetLocalSize();
    if(AllocatedSize.X<1 || AllocatedSize.Y<1) return;
    FVector2D Pixels=AllocatedSize;
    if(GetWorld() && GetWorld()->GetGameViewport()) GetWorld()->GetGameViewport()->GetViewportSize(Pixels);
    Viewport=FGHSTwinViewport::FromPixels(Pixels);
    // The first Slate allocation may still use its pre-viewport DPI scale. Do
    // not frame the camera or expose that temporary layout for even one frame.
    // This is a geometry condition, not a timer, and does not alter later resizes.
    if(bInitialLayoutPending && !Viewport.MatchesGeometry(AllocatedSize)) return;
    bInitialLayoutPending=false;
    if(bRoofInspectionOnly)
    {
        const bool bResized=!ViewSize.Equals(AllocatedSize,.5);
        ViewSize=AllocatedSize;Viewport.LogicalSize=ViewSize;Layout=FGHSTwinLayout::RoofInspection(ViewSize);
        if(bInitialViewPending && GetOwningPlayerPawn()) {Overview();bInitialViewPending=false;}
        else if(bResized)
            if(auto* Cam=Cast<AGHSWarehouseCameraPawn>(GetOwningPlayerPawn());Cam && Cam->IsOverviewFraming())
                Cam->FrameOverview(ViewSize,Layout.ScenePosition,Layout.SceneSize,0.f);
        const auto* R=Roof();
        RoofHUDMotion.Advance(R&&R->IsRoofClosed(),R&&R->IsOpening(),R&&R->IsInteriorAvailable(),DeltaSeconds);
        UpdateWarehousePOI();return;
    }
    // Menus use the approved 160ms fade/short slide; the drawer retains its 420ms motion.
    WarehouseMenuProgress=FMath::FInterpConstantTo(WarehouseMenuProgress,bWarehouseMenuOpen?1.f:0.f,DeltaSeconds,1.f/.16f);
    SearchMenuProgress=bSearchIsRemote?0.f:FMath::FInterpConstantTo(SearchMenuProgress,bSearchOpen?1.f:0.f,DeltaSeconds,1.f/.16f);
    const bool bViewportChanged=!ViewSize.Equals(AllocatedSize,.5);
    const bool bReframePanel=bPanelWidthChanged && !bPanelCollapsed && AllocatedSize.X>=900;
    bPanelWidthChanged=false;
    ViewSize=AllocatedSize;
    // Use the actual allocated geometry at the pixel boundary, including any
    // fractional Slate rounding during a window resize.
    Viewport.LogicalSize=ViewSize;
    PanelMotion.Advance(DeltaSeconds,bPanelCollapsed);
    PanelVisibilityProgress=PanelMotion.Progress;
    UpdateBrowserVisibility();
    if(bViewportChanged) POICadence.Invalidate();
    const FVector2D PreviousSceneSize=Layout.SceneSize;
    Layout=PanelMotion.LayoutFor(ViewSize,bPanelCollapsed && PanelVisibilityProgress<=0);
    if(!PreviousSceneSize.Equals(Layout.SceneSize,.5)) POICadence.Invalidate();
    if(bInitialViewPending && GetOwningPlayerPawn()) { Overview(); bInitialViewPending=false; }
    // A panel toggle changes UI/input bounds only; it must never initiate camera focus.
    else if((bViewportChanged || bReframePanel) && !SelectedId.IsEmpty() && !IsReplayActive()) Focus(SelectedId);
    else if(bViewportChanged || bReframePanel)
    {
        // Packaged windows can tick at a temporary narrow size before -ResX/-ResY
        // is applied. Recompute the untouched overview for the final viewport;
        // do not retain bottom-sheet framing or overwrite a user's orbit/pan/zoom.
        if(auto* Cam=Cast<AGHSWarehouseCameraPawn>(GetOwningPlayerPawn());Cam && Cam->IsOverviewFraming())
        {
            const auto Destination=PanelMotion.LayoutFor(ViewSize,bPanelCollapsed);
            Cam->FrameOverview(ViewSize,Destination.ScenePosition,Destination.SceneSize,0.f);
        }
    }
    // Keep the CEF viewport at its expanded size throughout and after the slide.
    // Resizing it to zero on close causes a relayout/blank frame on the next open.
    const auto Expanded=PanelMotion.LayoutFor(ViewSize);
    if(PanelSlot) { PanelSlot->SetPosition(Expanded.PanelPosition); PanelSlot->SetSize(Expanded.PanelSize); }
    UpdateBrowserViewport();
    if(Panel)
    {
        Panel->SetVisibility(PanelVisibilityProgress<=0 ? ESlateVisibility::Collapsed : ESlateVisibility::Visible);
        Panel->SetRenderOpacity(1.f);
        Panel->SetRenderTranslation(PanelMotion.Position(Expanded)-Expanded.PanelPosition);
    }
    if(ReplayOverlay && ReplayOverlaySlot && ReplayBrowserSlot)
    {
        const FVector2D OverlaySize=PanelMotion.ReplayTransportSize(ViewSize);
        const FVector2D BrowserSize(ViewSize.X,FGHSTwinPanelMotion::ReplayTransportHeight);
        const FVector2D OverlayPosition=PanelMotion.ReplayTransportPosition(ViewSize);
        const bool bChanged=!LastReplayViewport.Equals(BrowserSize,.1);
        const bool bMoving=PanelMotion.Progress!=PanelMotion.Target;
        ReplayOverlaySlot->SetPosition(OverlayPosition);ReplayOverlaySlot->SetSize(OverlaySize);
        // Animate the clip and HTML content, keeping CEF's backing texture stable.
        // Both layout and input bounds follow the drawer's existing 420ms curve.
        ReplayBrowserSlot->SetSize(BrowserSize);
        ReplayOverlay->SetVisibility(IsReplayActive()?ESlateVisibility::Visible:ESlateVisibility::Hidden);
        if(bReplayOverlayReady && IsReplayActive())
        {
            FString Script;
            if(bChanged) {Script=FString::Printf(TEXT("window.twinSetViewport && window.twinSetViewport(%.4f,%.4f);"),BrowserSize.X,BrowserSize.Y);LastReplayViewport=BrowserSize;}
            if(bChanged || FMath::Abs(LastReplayTransportWidth-OverlaySize.X)>.01 || bMoving!=bLastReplayTransportMoving)
            {
                Script+=FString::Printf(TEXT("window.twinReplayLayout && window.twinReplayLayout(%.4f,%s);"),OverlaySize.X,bMoving?TEXT("true"):TEXT("false"));
                LastReplayTransportWidth=OverlaySize.X;bLastReplayTransportMoving=bMoving;
            }
            if(!Script.IsEmpty()) ReplayOverlay->Evaluate(Script);
        }
    }
    // Search uses the same eased edge as the scene controls. Keep its dimensions
    // and responsive visibility stable while the drawer moves so it cannot snap
    // or suddenly appear at the final frame of the animation.
    if(SearchSlot) { SearchSlot->SetPosition(PanelMotion.SceneSearchPosition(ViewSize)); SearchSlot->SetSize(FVector2D(FMath::Max(0.,FMath::Min(332.,Expanded.SceneSize.X-160)),46)); }
    if(SearchBox) SearchBox->SetVisibility(Expanded.SceneSize.X>=720 ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
    const double Now=GetWorld()->GetTimeSeconds();
    {
        TRACE_CPUPROFILER_EVENT_SCOPE(GHSTwinHUD_SceneRefresh);
        if(UsesGHSScene() && !IsReplayActive())
        {
            SceneData.MaintainCache(128);
            if(Now>=NextRefresh) { SceneData.Refresh(GetWorld(),true); PushSnapshot(); NextRefresh=Now+2; }
        }
    }
    if(bSearchPending && (!SearchBox || !SearchBox->IsComposing()))
    {
        SearchQuery=PendingSearchText;bSearchPending=false;bSearchOpen=true;bSearchIsRemote=false;SearchRequestId=0;SearchClientId.Empty();RefreshSearch(0);
    }
    else if(bSearchOpen && SearchRevision!=SceneData.GetRevision()) RefreshSearch();
    PushSearchState();
    const bool bInterior=IsInteriorAvailable();
    const auto* R=Roof();
    const bool bRoofClosed=R && R->IsRoofClosed(),bRoofOpening=R && R->IsOpening(),bRoofClosing=R && R->IsClosing();
    RoofHUDMotion.Advance(bRoofClosed,bRoofOpening,bInterior,DeltaSeconds);
    if(bInterior!=bLastInteriorAvailable || bRoofClosed!=bLastRoofClosed || bRoofOpening!=bLastRoofOpening || bRoofClosing!=bLastRoofClosing)
    {
        bLastInteriorAvailable=bInterior;bLastRoofClosed=bRoofClosed;bLastRoofOpening=bRoofOpening;bLastRoofClosing=bRoofClosing;
        POICadence.Invalidate();PushSceneControls();
    }
    if(bInterior && !PendingInteriorAction.IsEmpty())
    {
        const FString Action=PendingInteriorAction,Id=PendingInteriorId;const bool bFocus=bPendingInteriorFocus;
        PendingInteriorAction.Empty();PendingInteriorId.Empty();
        if(Action==TEXT("select")) SelectObject(Id,bFocus);
        else if(Action==TEXT("focus")) Focus(Id);
        else if(Action==TEXT("region")) FocusRegion(Id);
    }
    if(auto* Replay=ReplaySession();Replay && Replay->IsReplaying())
    {
        const FVector4 Rect=GetReplaySceneRect();
        Replay->Advance(DeltaSeconds,ViewSize,FVector2D(Rect.X+Rect.Z*.5,Rect.Y+Rect.W*.5));
        if(Now>=NextReplayPush) {PushReplayState();NextReplayPush=Now+.1;}
        bWarehousePOIVisible=false;bSelectedScreenBoundsValid=false;
        DeviceHover={};LastHoverPointer.Reset();UpdateReplayPOIs(DeltaSeconds);return;
    }
    if(bReplayPOIs) ClearReplayPOIs();
    UpdateWarehousePOI();
    if(!UsesGHSScene() && !MPRRackInventory) return;
    if(MPRRackInventory && !SelectedId.IsEmpty() && !SceneData.IsObjectVisible(SelectedId)) ClearSelection();
    UpdateSelectedScreenBounds();
    if(!bInterior || !bShowPOIs || !GetOwningPlayer())
    { DeviceHover={};LastHoverPointer.Reset();VisibleLabels.Reset();PreviousVisibleLabels.Reset();PreviousPositions.Reset();LabelAges.Reset();return; }
    auto* Cam=Cast<AGHSWarehouseCameraPawn>(GetOwningPlayerPawn());
    const bool bAggregate=Cam && Cam->SpringArmComponent->TargetArmLength>14000 && Density!=TEXT("all");
    const bool bCandidatesChanged=POICadence.Consume(Now,SceneData.GetRevision(),bAggregate);
    if(bCandidatesChanged) RebuildPOICandidates(bAggregate);
    // Fast movement may expose a different candidate between cadence ticks. It only
    // repeats visibility layout; it does not regenerate catalogue strings or groups.
    const FRotator Rotation=Cam?Cam->GetActorRotation():FRotator::ZeroRotator;
    const FVector Location=Cam?Cam->GetActorLocation():FVector::ZeroVector;
    const FRotator Delta=(Rotation-LastLayoutRotation).GetNormalized();
    const bool bFastMovement=FMath::Abs(Delta.Yaw)>2.5 || FMath::Abs(Delta.Pitch)>2.5 || FVector::DistSquared(Location,LastLayoutLocation)>40000;
    const bool bRelayout=bCandidatesChanged || bViewportChanged || bFastMovement;
    if(bRelayout) {LastLayoutRotation=Rotation;LastLayoutLocation=Location;}
    UpdateVisiblePOIs(DeltaSeconds,bRelayout);
    UpdateDeviceHover(DeltaSeconds);
}
void UGHSTwinHUDWidget::ClearReplayPOIs()
{
    bReplayPOIs=false;Labels.Reset();VisibleLabels.Reset();PreviousVisibleLabels.Reset();
    PreviousPositions.Reset();LabelAges.Reset();POICadence.Invalidate();
}
void UGHSTwinHUDWidget::UpdateReplayPOIs(float DeltaSeconds)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(GHSTwinHUD_ReplayPOIs);
    auto* Session=ReplaySession();auto* PC=GetOwningPlayer();
    auto* Replay=Session?Session->GetReplayActor():nullptr;
    if(!Replay || !PC || !IsInteriorAvailable()) {VisibleLabels.Reset();return;}
    const auto& Simulation=Replay->GetSimulation();
    if(!bReplayPOIs)
    {
        ClearReplayPOIs();bReplayPOIs=true;Labels.SetNum(GHSReplay::DeviceCount);++CandidateBuildCount;
    }
    ++VisibleProjectionFrames;VisibleLabels.Reset();
    const double Bottom=FMath::Min(Layout.ScenePosition.Y+Layout.SceneSize.Y-8,
        PanelMotion.ReplayTransportPosition(ViewSize).Y-12);
    const FBox2D Bounds(Layout.ScenePosition+FVector2D(8,8),FVector2D(Layout.ScenePosition.X+Layout.SceneSize.X-8,Bottom));
    TArray<FBox2D> Blocked,Occupied;
    Blocked.Reserve(14);Occupied.Reserve(GHSReplay::DeviceCount);
    auto Block=[&](FVector2D At,FVector2D Size){if(Size.X>0 && Size.Y>0) Blocked.Add(FBox2D(At,At+Size));};
    Block(ReplayRoutePosition(Layout),ReplayRouteSize);
    if(IsSceneSearchVisible()) Block(GetSceneSearchPosition(),GetSceneSearchSize());
    if(bSearchOpen && !bSearchIsRemote && IsSceneSearchVisible()) Block(SearchLayout().Position,SearchLayout().Size);
    if(bWarehouseMenuOpen) Block(FGHSTwinHeaderLayout::Calculate(ViewSize.X).RegionMenuPosition(),WarehouseMenuSize);
    if(PanelVisibilityProgress>0) Block(GetPanelVisualPosition(),GetPanelVisualSize());
    Block(GetSceneControlsPosition(),FVector2D(48,132));
    FVector2D Anchors[GHSReplay::DeviceCount];bool Projected[GHSReplay::DeviceCount]={};
    TArray<int32> Order;Order.Reserve(GHSReplay::DeviceCount);
    for(int32 I=0;I<GHSReplay::DeviceCount;++I)
    {
        auto& L=Labels[I];const auto& T=Simulation.Tracks[I];const auto& P=Simulation.Poses[I];
        const FString Id=UTF8_TO_TCHAR(T.Id.c_str()),Status=P.Status?UTF8_TO_TCHAR(P.Status->c_str()):TEXT("");
        if(L.Id!=Id || L.Status!=Status)
        {
            L.Id=Id;L.Kind=I<GHSReplay::ForkCount?TEXT("forklift"):TEXT("truck");
            L.DisplayTitle=UTF8_TO_TCHAR(T.Name.c_str());L.Text=L.DisplayTitle;L.Status=Status;L.State=GHSReplayPOI::CompactStatus(Status);
            const auto Kind=GHSReplayPOI::StatusKind(Status);
            L.bAlert=Kind==GHSReplayPOI::EStatus::Fault;
            L.Accent=C(Kind==GHSReplayPOI::EStatus::Fault?TEXT("B53743"):Kind==GHSReplayPOI::EStatus::Waiting?TEXT("92580D"):Kind==GHSReplayPOI::EStatus::Idle?TEXT("64748B"):TEXT("087B68"));
            L.TitleMetrics=GHSTwinTypography::Measure(L.DisplayTitle,Font(14));L.StateMetrics=GHSTwinTypography::Measure(L.State,Font(12));
            L.BadgeWidth=FMath::Max(60.,L.StateMetrics.Size.X+24.);
            L.Size=FVector2D(FMath::Max(200.,55+L.TitleMetrics.Size.X+12+L.BadgeWidth+8),45);
        }
        L.bSelected=L.Id==Session->GetSelectedId();L.bFollowing=L.Id==Session->GetFollowId();
        if(!P.Visible) continue;
        FVector Center,Extent;FRotator Rotation;
        if(!Replay->ResolveDevice(L.Id,Center,Rotation,Extent)) continue;
        L.WorldLocation=Center+FVector(0,0,Extent.Z+24);
        ++PointProjectionCount;FVector2D Pixel;
        if(!PC->ProjectWorldLocationToScreen(L.WorldLocation,Pixel,false)) continue;
        Anchors[I]=Viewport.ToLogical(Pixel);Projected[I]=Bounds.IsInside(Anchors[I]);
        if(Projected[I]) {Order.Add(I);Block(Anchors[I]-FVector2D(12,12),FVector2D(24,24));}
    }
    Order.StableSort([&](int32 A,int32 B)
    {
        const int32 PA=Labels[A].bFollowing?3:Labels[A].bSelected?2:Labels[A].bAlert?1:0;
        const int32 PB=Labels[B].bFollowing?3:Labels[B].bSelected?2:Labels[B].bAlert?1:0;
        return PA>PB;
    });
    float CursorX=0,CursorY=0;const bool bCursor=PC->GetMousePosition(CursorX,CursorY);
    const FVector2D ReplayCursorPosition=Viewport.ToLogical(FVector2D(CursorX,CursorY));TSet<FString> Current;
    for(const int32 I:Order)
    {
        auto& L=Labels[I];const FVector2D Screen=Anchors[I];FVector2D At,Previous=L.Position+Screen-L.Anchor;
        const FVector2D* Preferred=PreviousPositions.Contains(L.Id)?&Previous:nullptr;
        if(!GHSReplayPOI::Place(Screen,L.Size,Bounds,Blocked,Occupied,Preferred,At)) continue;
        Occupied.Add(FBox2D(At,At+L.Size));Current.Add(L.Id);PreviousPositions.Add(L.Id,At);
        L.Position=At;L.Anchor=Screen;L.bHovered=bCursor && Inside(ReplayCursorPosition,At,L.Size);
        float& Age=LabelAges.FindOrAdd(L.Id);Age+=FMath::Max(0.f,DeltaSeconds);
        L.Opacity=FMath::Min(GHSHUDMotion::Progress(Age),RoofHUDMotion.InteriorOpacity());VisibleLabels.Add(I);
    }
    for(auto It=LabelAges.CreateIterator();It;++It) if(!Current.Contains(It.Key())) {PreviousPositions.Remove(It.Key());It.RemoveCurrent();}
}
void UGHSTwinHUDWidget::RebuildPOICandidates(bool bAggregate)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(GHSTwinHUD_POICandidates);
    ++CandidateBuildCount;
    auto Points=SceneData.Points();
    if(!SelectedId.IsEmpty() && !Points.ContainsByPredicate([this](const FGHSTwinPoint& P){return P.Id==SelectedId;}))
    {
        FVector Location;
        if(SceneData.ResolvePoint(SelectedId,Location))
        {
            const auto Selection=SceneData.SelectedMaterialDetails(SelectedId);
            const bool bFloor=Selection ? Selection->GetStringField(TEXT("type"))==TEXT("floor")
                                        : SceneData.LocationLabel(SelectedId).Contains(TEXT("地堆"));
            Points.Add({SelectedId,bFloor?TEXT("地堆物料"):TEXT("货架物料"),TEXT("material"),TEXT("scene"),Location,false});
        }
    }
    if(bAggregate)
    {
        TMap<FString,FGHSTwinPoint> Groups; TMap<FString,int32> Counts; TArray<FGHSTwinPoint> Chosen;
        for(const auto& P:Points)
        {
            if(P.Id==SelectedId || P.Id.StartsWith(TEXT("REGION:"))) { Chosen.Add(P); continue; }
            auto& Group=Groups.FindOrAdd(P.Kind); Group.Kind=P.Kind; Group.Location+=P.Location; Group.bAlert|=P.bAlert;
            if(P.Status==TEXT("fault")) Group.Status=TEXT("fault"); else if(P.bAlert && Group.Status!=TEXT("fault")) Group.Status=TEXT("warning");
            ++Counts.FindOrAdd(P.Kind);
        }
        static const TMap<FString,FString> Names{{TEXT("agv"),TEXT("AGV")},{TEXT("forklift"),TEXT("人工叉车")},{TEXT("stacker"),TEXT("堆高车")},{TEXT("truck"),TEXT("装卸车")},{TEXT("charger"),TEXT("充电设施")},{TEXT("rack"),TEXT("货架区")}};
        for(auto& Entry:Groups) { auto& P=Entry.Value; P.Location/=Counts[Entry.Key]; P.Id=TEXT("GROUP:")+Entry.Key; const FString* Name=Names.Find(Entry.Key); P.Title=Entry.Key==TEXT("rack")?TEXT("货架区域"):FString::Printf(TEXT("%s · %d"),Name?**Name:*Entry.Key,Counts[Entry.Key]); Chosen.Add(P); }
        Points=MoveTemp(Chosen);
    }
    Points.StableSort([this](const FGHSTwinPoint& A,const FGHSTwinPoint& B) { if(A.Id==B.Id) return false; const bool AS=A.Id==SelectedId || A.Id==ActiveRegionId, BS=B.Id==SelectedId || B.Id==ActiveRegionId; if(AS!=BS) return AS; return A.bAlert && !B.bAlert; });
    Labels.Reset();Labels.Reserve(Points.Num());
    for(const auto& P:Points)
    {
        FLabel L;L.Id=P.Id;L.Text=P.Title;L.Kind=P.Kind;L.Status=P.Status;L.WorldLocation=P.Location;L.bAlert=P.bAlert;
        L.bRegion=P.Id.StartsWith(TEXT("REGION:"));L.bGroup=P.Id.StartsWith(TEXT("GROUP:"));

        L.DisplayTitle=L.bRegion || L.bGroup || L.Kind==TEXT("material") ? L.Text : L.Id.Len()<22?L.Id:TEXT("货架物料");
        L.State=TEXT("待接入");L.Accent=C(TEXT("8490A2"));
        if(L.Status==TEXT("running") || L.Status==TEXT("charging")) {L.State=L.Status==TEXT("charging")?TEXT("充电中"):TEXT("运行");L.Accent=C(TEXT("087B68"));}
        else if(L.Status==TEXT("fault")) {L.State=TEXT("故障");L.Accent=C(TEXT("B53743"));}
        else if(L.Status==TEXT("warning") || L.bAlert) {L.State=TEXT("预警");L.Accent=C(TEXT("92580D"));}
        else if(L.Status==TEXT("idle")) L.State=TEXT("待机");
        else if(L.Status==TEXT("offline")) L.State=TEXT("离线");
        else if(L.Status==TEXT("scene")) {L.State=TEXT("场景");L.Accent=C(TEXT("356BFA"));}
        if(L.bGroup && !L.bAlert) L.State=TEXT("设备");
        L.TitleMetrics=GHSTwinTypography::Measure(L.DisplayTitle,Font(14));L.StateMetrics=GHSTwinTypography::Measure(L.State,Font(12));
        L.BadgeWidth=FMath::Max(60.,L.StateMetrics.Size.X+24.);
        L.Size=FVector2D(L.bRegion?174.:FMath::Max(L.bGroup?232.:200.,55+L.TitleMetrics.Size.X+12+L.BadgeWidth+8),45);
        Labels.Add(MoveTemp(L));
    }
}
void UGHSTwinHUDWidget::UpdateSelectedScreenBounds()
{
    TRACE_CPUPROFILER_EVENT_SCOPE(GHSTwinHUD_SelectedProjection);
    bSelectedScreenBoundsValid=false;
    if(!IsInteriorAvailable() || SelectedId.IsEmpty() || !GetOwningPlayer()) return;
    FVector Center,Extent;if(!SceneData.Resolve(SelectedId,Center,Extent)) return;
    SelectedScreenMin=FVector2D(1.e8,1.e8);SelectedScreenMax=FVector2D(-1.e8,-1.e8);
    for(int32 I=0;I<8;++I)
    {
        FVector2D P;
        ++SelectionProjectionCount;
        if(!GetOwningPlayer()->ProjectWorldLocationToScreen(Center+Extent*FVector(I&1?1:-1,I&2?1:-1,I&4?1:-1),P,false)) return;
        P=Viewport.ToLogical(P);
        SelectedScreenMin.X=FMath::Min(SelectedScreenMin.X,P.X);SelectedScreenMin.Y=FMath::Min(SelectedScreenMin.Y,P.Y);
        SelectedScreenMax.X=FMath::Max(SelectedScreenMax.X,P.X);SelectedScreenMax.Y=FMath::Max(SelectedScreenMax.Y,P.Y);
    }
    bSelectedScreenBoundsValid=true;
}
void UGHSTwinHUDWidget::UpdateVisiblePOIs(float DeltaSeconds,bool bRelayout)
{
    TRACE_CPUPROFILER_EVENT_SCOPE(GHSTwinHUD_VisibleProjection);
    ++VisibleProjectionFrames;
    Swap(VisibleLabels,PreviousVisibleLabels);VisibleLabels.Reset();
    const int32 Maximum=Density==TEXT("minimal")?6:Density==TEXT("all")?32:16;
    const FVector2D SelectedMin=SelectedScreenMin-FVector2D(8,8),SelectedMax=SelectedScreenMax+FVector2D(8,8);
    TSet<FString> Current;
    float CursorX=0,CursorY=0;const bool bCursor=GetOwningPlayer()->GetMousePosition(CursorX,CursorY);
    const FVector2D LogicalCursor=Viewport.ToLogical(FVector2D(CursorX,CursorY));
    const int32 Count=bRelayout?Labels.Num():PreviousVisibleLabels.Num();
    for(int32 I=0;I<Count;++I)
    {
        const int32 Index=bRelayout?I:PreviousVisibleLabels[I];
        if(!Labels.IsValidIndex(Index)) continue;
        auto& L=Labels[Index];FVector World=L.WorldLocation;
        // Aggregates intentionally retain the 100ms centroid. Actual objects and
        // selected CAD instances resolve their current world anchor on every frame.
        if(!L.bGroup && !SceneData.ResolvePoint(L.Id,World)) continue;
        ++PointProjectionCount;
        FVector2D Screen;if(!GetOwningPlayer()->ProjectWorldLocationToScreen(World,Screen,false)) continue;
        Screen=Viewport.ToLogical(Screen);
        const bool Selected=L.Id==SelectedId || L.Id==ActiveRegionId;
        const FVector2D Size=L.Size;
        FVector2D At=Screen-FVector2D(Size.X*.5,Size.Y+28);
        if(!Layout.IsScenePoint(At-FVector2D(4,4)) || !Layout.IsScenePoint(At+Size+FVector2D(4,4)) || At.Y<Layout.HeaderHeight+64) continue;
        bool Overlap=false;const FVector2D Original=At;
        const int32 Attempts=Selected || L.bGroup || L.bRegion?7:1;
        for(int32 Attempt=0;Attempt<Attempts;++Attempt)
        {
            At=Original+FVector2D(0,Attempt==0?0:((Attempt+1)/2)*60*(Attempt%2?-1:1));
            Overlap=!Layout.IsScenePoint(At) || !Layout.IsScenePoint(At+Size) || At.Y<Layout.HeaderHeight+66;
            if(Inside(Screen,At-FVector2D(14,14),Size+FVector2D(28,28))) Overlap=true;
            if(!Selected && bSelectedScreenBoundsValid && At.X<SelectedMax.X && At.X+Size.X>SelectedMin.X && At.Y<SelectedMax.Y && At.Y+Size.Y>SelectedMin.Y) Overlap=true;
            for(int32 ExistingIndex:VisibleLabels)
            {
                const auto& Existing=Labels[ExistingIndex];
                if(FMath::Abs((At+Size*.5-Existing.Position-Existing.Size*.5).X)<(Size.X+Existing.Size.X)*.5+12 && FMath::Abs((At+Size*.5-Existing.Position-Existing.Size*.5).Y)<(Size.Y+Existing.Size.Y)*.5+12) {Overlap=true;break;}
            }
            if(!Overlap) break;
        }
        if(Overlap && !Selected) continue;
        // Check the final smoothed point against the same view and UI constraints as placement.
        if(auto* Previous=PreviousPositions.Find(L.Id)) At=GHSHUDMotion::FollowPosition(*Previous,At,DeltaSeconds);
        if(!Layout.IsScenePoint(At) || !Layout.IsScenePoint(At+Size)) continue;
        bool bCovered=false;
        for(const int32 ExistingIndex:VisibleLabels)
        {
            const auto& E=Labels[ExistingIndex];
            if(FBox2D(At,At+Size).Intersect(FBox2D(E.Position-FVector2D(4),E.Position+E.Size+FVector2D(4)))) {bCovered=true;break;}
        }
        if(bCovered) continue;
        PreviousPositions.Add(L.Id,At);Current.Add(L.Id);
        float& Age=LabelAges.FindOrAdd(L.Id);Age+=DeltaSeconds;
        L.Position=At;L.Anchor=Screen;L.bSelected=Selected;L.bHovered=bCursor && Inside(LogicalCursor,At,Size);
        L.Opacity=FMath::Min(GHSHUDMotion::Progress(Age),RoofHUDMotion.InteriorOpacity());
        VisibleLabels.Add(Index);if(VisibleLabels.Num()>=Maximum) break;
    }
    for(auto It=LabelAges.CreateIterator();It;++It) if(!Current.Contains(It.Key())) {PreviousPositions.Remove(It.Key());It.RemoveCurrent();}
}
const UGHSTwinHUDWidget::FLabel* UGHSTwinHUDWidget::HoveredDeviceLabel() const
{
    if(DeviceHover.Id.IsEmpty()) return nullptr;
    for(int32 Index:VisibleLabels)
        if(Labels.IsValidIndex(Index) && Labels[Index].Id==DeviceHover.Id) return &Labels[Index];
    return nullptr;
}
void UGHSTwinHUDWidget::UpdateDeviceHover(float DeltaSeconds)
{
    auto* PC=Cast<AGHSWarehousePlayerController>(GetOwningPlayer());
    FVector2D Pixel;
    float TouchX=0,TouchY=0;bool bTouch=false;
    if(PC) PC->GetInputTouchState(ETouchIndex::Touch1,TouchX,TouchY,bTouch);
    if(!PC || bTouch || PC->DragMode!=EGHSWarehouseDragMode::None || bSearchOpen || bWarehouseMenuOpen || DevicePreviewLayer ||
        !PC->GetMousePosition(Pixel.X,Pixel.Y))
    {
        DeviceHover={};LastHoverPointer.Reset();return;
    }
    const FVector2D Pointer=Viewport.ToLogical(Pixel);
    const bool bMoved=LastHoverPointer.IsSet() && !LastHoverPointer.GetValue().Equals(Pointer,.25);
    // A stationary cursor at startup or after closing a panel must not open a preview by itself.
    LastHoverPointer=Pointer;
    const FLabel* Hit=nullptr;
    if(IsScenePoint(Pixel))
    {
        if(DeviceHover.Motion.Opacity()>0 && Inside(Pointer,DeviceHover.Card,DeviceHover.Size)) Hit=HoveredDeviceLabel();
        if(!Hit)
        {
            for(int32 I=VisibleLabels.Num()-1;I>=0;--I)
            {
                const auto& Label=Labels[VisibleLabels[I]];
                if(Inside(Pointer,Label.Position,Label.Size))
                {
                    if(!Label.bGroup && !Label.bRegion && DeviceTypeLabel(Label.Kind)) Hit=&Label;
                    break;
                }
            }
        }
    }
    if(Hit && Hit->Id!=DeviceHover.Id)
    {
        DeviceHover={};
        if(!bMoved) return;
        DeviceHover.Id=Hit->Id;
        DeltaSeconds=0.f; // The time before the first hit belongs to the previous target.
    }
    if(DeviceHover.Id.IsEmpty()) return;
    DeviceHover.Motion.Advance(Hit!=nullptr,DeltaSeconds);
    if(!Hit)
    {
        Hit=HoveredDeviceLabel();
        if(!Hit || DeviceHover.Motion.Opacity()<=0) { DeviceHover={};return; }
    }
    const FVector2D Min=Layout.ScenePosition+FVector2D(6,6), Max=Layout.ScenePosition+Layout.SceneSize-FVector2D(6,6);
    const double Width=FMath::Min(348.,Max.X-Min.X);
    if(Width<235. || Max.Y-Min.Y<160.) { DeviceHover={};return; }
    DeviceHover.Size={Width,160};
    const double Below=Hit->Position.Y+Hit->Size.Y-1;
    const bool bBelow=Below+160<=Max.Y;
    const double Offset=(bBelow?-1.:1.)*GHSHUDMotion::EntryOffset().Y*(1.-DeviceHover.Motion.Opacity());
    DeviceHover.Card={FMath::Clamp(Hit->Position.X,Min.X,Max.X-Width),
        FMath::Clamp((bBelow?Below:Hit->Position.Y-159)+Offset,Min.Y,Max.Y-160)};
}
FString UGHSTwinHUDWidget::GetPOIReport() const
{
    TArray<TSharedPtr<FJsonValue>> Items;
    if(ShouldDrawWarehousePOI())
    {
        auto Item=MakeShared<FJsonObject>();Item->SetStringField(TEXT("id"),TEXT("WAREHOUSE:")+WarehouseBrand);
        Item->SetStringField(TEXT("title"),WarehouseTitle);
        Item->SetStringField(TEXT("icon"),TEXT("warehouse"));Item->SetNumberField(TEXT("x"),WarehousePOIPosition.X);Item->SetNumberField(TEXT("y"),WarehousePOIPosition.Y);
        Item->SetNumberField(TEXT("width"),WarehousePOISize.X);Item->SetNumberField(TEXT("height"),WarehousePOISize.Y);Items.Add(MakeShared<FJsonValueObject>(Item));
        Item->SetNumberField(TEXT("opacity"),RoofHUDMotion.WarehouseOpacity());Item->SetBoolField(TEXT("interactive"),Roof()->IsRoofClosed());
    }
    if(IsInteriorAvailable()) for(const int32 Index:VisibleLabels)
    {
        const auto& Label=Labels[Index];
        auto Item=MakeShared<FJsonObject>(); Item->SetStringField(TEXT("id"),Label.Id); Item->SetStringField(TEXT("icon"),Label.Kind);
        Item->SetBoolField(TEXT("selected"),Label.bSelected); Item->SetNumberField(TEXT("height"),Label.Size.Y);
        Item->SetBoolField(TEXT("following"),Label.bFollowing);Item->SetNumberField(TEXT("width"),Label.Size.X);
        Item->SetStringField(TEXT("title"),Label.DisplayTitle);Item->SetStringField(TEXT("status"),Label.Status);
        Item->SetStringField(TEXT("state"),Label.State);Item->SetStringField(TEXT("statusText"),Label.State);
        Item->SetStringField(TEXT("accent"),Label.Accent.ToFColorSRGB().ToHex());Item->SetNumberField(TEXT("badgeWidth"),Label.BadgeWidth);
        Item->SetNumberField(TEXT("anchorX"),Label.Anchor.X);Item->SetNumberField(TEXT("anchorY"),Label.Anchor.Y);
        Item->SetNumberField(TEXT("opacity"),Label.Opacity);
        Item->SetStringField(TEXT("fill"),Label.bSelected?TEXT("356BFA"):TEXT("FFFFFF"));
        Item->SetNumberField(TEXT("x"),Label.Position.X); Item->SetNumberField(TEXT("y"),Label.Position.Y);
        Item->SetNumberField(TEXT("titleInkTop"),Label.TitleMetrics.CenteredOriginY(Label.Size.Y)+Label.TitleMetrics.InkTop);
        Item->SetNumberField(TEXT("titleInkBottom"),Label.TitleMetrics.CenteredOriginY(Label.Size.Y)+Label.TitleMetrics.InkBottom);
        Item->SetNumberField(TEXT("badgeHeight"),24);
        Item->SetNumberField(TEXT("badgeInkTop"),Label.StateMetrics.CenteredOriginY(24)+Label.StateMetrics.InkTop);
        Item->SetNumberField(TEXT("badgeInkBottom"),Label.StateMetrics.CenteredOriginY(24)+Label.StateMetrics.InkBottom);
        Items.Add(MakeShared<FJsonValueObject>(Item));
    }
    auto Root=MakeShared<FJsonObject>(); Root->SetArrayField(TEXT("labels"),Items); Root->SetNumberField(TEXT("selectionStroke"),6);
    if(DeviceHover.Motion.Opacity()>0)
        if(const auto* Device=HoveredDeviceLabel())
        {
            auto Preview=MakeShared<FJsonObject>();
            Preview->SetNumberField(TEXT("opacity"),DeviceHover.Motion.Opacity());
            Preview->SetBoolField(TEXT("interactive"),DeviceHover.Motion.IsInteractive());
            Preview->SetStringField(TEXT("id"),Device->Id);Preview->SetStringField(TEXT("type"),Device->Kind);
            Preview->SetStringField(TEXT("status"),Device->Status);Preview->SetStringField(TEXT("state"),Device->State);
            Preview->SetNumberField(TEXT("x"),DeviceHover.Card.X);Preview->SetNumberField(TEXT("y"),DeviceHover.Card.Y);
            Preview->SetNumberField(TEXT("width"),DeviceHover.Size.X);Preview->SetNumberField(TEXT("height"),DeviceHover.Size.Y);
            Root->SetObjectField(TEXT("deviceHover"),Preview);
        }
    Root->SetStringField(TEXT("warehouseId"),ActiveWarehouseId);
    Root->SetBoolField(TEXT("replay"),IsReplayActive());
    Root->SetBoolField(TEXT("interiorAvailable"),IsInteriorAvailable());
    Root->SetStringField(TEXT("pendingNavigation"),PendingInteriorAction);
    Root->SetStringField(TEXT("pendingNavigationId"),PendingInteriorId);
    Root->SetNumberField(TEXT("warehousePOIOpacity"),ShouldDrawWarehousePOI()?RoofHUDMotion.WarehouseOpacity():0.f);
    Root->SetNumberField(TEXT("interiorLabelOpacity"),IsInteriorAvailable()?RoofHUDMotion.InteriorOpacity():0.f);
    if(const auto* R=Roof())
    {Root->SetBoolField(TEXT("roofClosed"),R->IsRoofClosed());Root->SetBoolField(TEXT("roofOpening"),R->IsOpening());Root->SetBoolField(TEXT("roofClosing"),R->IsClosing());Root->SetBoolField(TEXT("roofTransitioning"),R->IsTransitioning());Root->SetNumberField(TEXT("roofProgress"),R->GetOpenProgress());}
    if(bDiagnostics && !bRoofInspectionOnly)
    {
        const auto Header=FGHSTwinHeaderLayout::Calculate(ViewSize.X);
        auto Clock=MakeShared<FJsonObject>();
        Clock->SetStringField(TEXT("time"),WarehouseClock.TimeText);Clock->SetStringField(TEXT("date"),WarehouseClock.DateText);
        Clock->SetStringField(TEXT("zone"),WarehouseTimeZone);Clock->SetNumberField(TEXT("headerHeight"),Header.Height);
        Clock->SetNumberField(TEXT("width"),ViewSize.X);Clock->SetNumberField(TEXT("addressX"),Header.AddressPosition.X);Clock->SetNumberField(TEXT("addressY"),Header.AddressPosition.Y);
        Clock->SetNumberField(TEXT("clockX"),Header.ClockPosition.X);Clock->SetNumberField(TEXT("clockY"),Header.ClockPosition.Y);
        Root->SetObjectField(TEXT("warehouseClock"),Clock);
        TArray<TSharedPtr<FJsonValue>> Regions;
        for(const auto& Point:SceneData.Points()) if(Point.Id.StartsWith(TEXT("REGION:")))
        {
            auto Region=MakeShared<FJsonObject>();Region->SetStringField(TEXT("id"),Point.Id);
            Region->SetArrayField(TEXT("worldPosition"),{MakeShared<FJsonValueNumber>(Point.Location.X),MakeShared<FJsonValueNumber>(Point.Location.Y),MakeShared<FJsonValueNumber>(Point.Location.Z)});
            Regions.Add(MakeShared<FJsonValueObject>(Region));
        }
        Root->SetArrayField(TEXT("regionPoints"),Regions);
    }
    auto Work=MakeShared<FJsonObject>();Work->SetNumberField(TEXT("candidateBuilds"),double(CandidateBuildCount));
    Work->SetNumberField(TEXT("projectionFrames"),double(VisibleProjectionFrames));Work->SetNumberField(TEXT("pointProjections"),double(PointProjectionCount));
    Work->SetNumberField(TEXT("selectionProjections"),double(SelectionProjectionCount));Work->SetNumberField(TEXT("candidateCount"),Labels.Num());
    Work->SetBoolField(TEXT("browserActive"),bBrowserActive);Work->SetBoolField(TEXT("diagnostics"),bDiagnostics);
    const auto Cache=SceneData.GetCacheStats();
    Work->SetNumberField(TEXT("worldScans"),double(Cache.WorldScans));Work->SetNumberField(TEXT("snapshotSerializations"),double(Cache.SnapshotSerializations));
    Root->SetObjectField(TEXT("performance"),Work);
    FString Out; FJsonSerializer::Serialize(Root,TJsonWriterFactory<>::Create(&Out)); return Out;
}
int32 UGHSTwinHUDWidget::NativePaint(const FPaintArgs& Args,const FGeometry& G,const FSlateRect& Clip,FSlateWindowElementList& Elements,int32 Layer,const FWidgetStyle& Style,bool Enabled) const
{
    TRACE_CPUPROFILER_EVENT_SCOPE(GHSTwinHUD_Paint);
    if(bInitialLayoutPending) return Layer;
    Layer=Super::NativePaint(Args,G,Clip,Elements,Layer,Style,Enabled);
    float DrawOpacity=1;
    auto Box=[&](FVector2D At,FVector2D Size,FLinearColor Fill,float Radius=0.f,FLinearColor Border=FLinearColor::Transparent,float BorderWidth=1.f)
    { Fill.A*=DrawOpacity;Border.A*=DrawOpacity;FSlateRoundedBoxBrush Brush(FLinearColor::White,Radius,Border,Border.A>0?BorderWidth:0); FSlateDrawElement::MakeBox(Elements,++Layer,G.ToPaintGeometry(Size,FSlateLayoutTransform(At)),&Brush,ESlateDrawEffect::None,Fill); };
    auto Text=[&](FVector2D At,const FString& Value,int Size,FLinearColor Color)
    { Color.A*=DrawOpacity;FSlateDrawElement::MakeText(Elements,++Layer,G.ToPaintGeometry(FVector2D(600,Size+10),FSlateLayoutTransform(At)),Value,Font(Size),ESlateDrawEffect::None,Color); };
    auto Line=[&](FVector2D A,FVector2D B,FLinearColor Color,float Width=1.f)
    { FSlateDrawElement::MakeLines(Elements,++Layer,G.ToPaintGeometry(),TArray<FVector2D>{A,B},ESlateDrawEffect::None,Color,true,Width); };
    const FLinearColor Blue=C(TEXT("2569F0")),Ink=C(TEXT("222222")),Muted=C(TEXT("626367")),Pale=C(TEXT("E0EAF8")),EdgeColor=C(TEXT("DADDE3"));
    auto Caption=[&](FVector2D At,const FString& Value,int Size,double Height,FLinearColor Color)
    {Text(At+FVector2D(0,GHSTwinTypography::Measure(Value,Font(Size)).CenteredOriginY(Height)),Value,Size,Color);};
    auto WarehouseIcon=[&](FVector2D At,double Scale,FLinearColor Color)
    {
        auto Stroke=[&](FVector2D A,FVector2D B){Line(At+A*Scale,At+B*Scale,Color,1.6f);};
        Stroke({0,7},{10,1});Stroke({10,1},{20,7});Stroke({2,7},{2,19});Stroke({2,19},{18,19});Stroke({18,19},{18,7});
        Stroke({6,19},{6,10});Stroke({6,10},{14,10});Stroke({14,10},{14,19});Stroke({6,14},{14,14});
    };
    auto DrawWarehousePOI=[&]()
    {
        if(ShouldDrawWarehousePOI())
        {
            DrawOpacity=RoofHUDMotion.WarehouseOpacity();
            const FVector2D At=WarehousePOIPosition,Anchor=WarehousePOIAnchor,Size=WarehousePOISize;
            const bool Opening=Roof()->IsOpening();
            Line(At+FVector2D(Size.X*.5,Size.Y),Anchor,Blue.CopyWithNewOpacity(DrawOpacity),2);
            Box(Anchor-FVector2D(11,5),FVector2D(22,10),FLinearColor::White,5,Blue);
            Box(Anchor-FVector2D(3,3),FVector2D(6,6),Blue,3);
            Box(At+FVector2D(0,3),Size,FLinearColor(.03,.05,.08,.09),18);
            Box(At,Size,Opening?Blue:FLinearColor::White,18,bWarehousePOIHovered || Opening?Blue:EdgeColor,bWarehousePOIHovered?2:1);
            Box(At+FVector2D(9,9),FVector2D(40,40),Opening?FLinearColor::White:Pale,20);
            WarehouseIcon(At+FVector2D(18,18),1.1,Blue.CopyWithNewOpacity(DrawOpacity));
            FString Code,Title;
            if(!WarehouseTitle.Split(TEXT(" · "),&Code,&Title)) {Code=bRoofInspectionOnly?TEXT("MPR"):TEXT("GHS");Title=WarehouseTitle;}
            Caption(At+FVector2D(60,0),Code,12,58,Opening?FLinearColor::White:Blue);
            Caption(At+FVector2D(102,0),Opening?TEXT("打开中"):Title,14,58,Opening?FLinearColor::White:Ink);
            const FVector2D Arrow=At+FVector2D(161,13.5);
            Box(Arrow,FVector2D(31,31),Opening?FLinearColor::White:bWarehousePOIHovered?Pale:C(TEXT("F5F7FC")),15.5f);
            Line(Arrow+FVector2D(13,10),Arrow+FVector2D(18,15.5),Blue.CopyWithNewOpacity(DrawOpacity),1.75f);
            Line(Arrow+FVector2D(18,15.5),Arrow+FVector2D(13,21),Blue.CopyWithNewOpacity(DrawOpacity),1.75f);
            DrawOpacity=1.f;
        }
    };
    if(bRoofInspectionOnly)
    {
        DrawWarehousePOI();
        const FVector2D Controls=ViewSize-FVector2D(72,198);
        const TCHAR* Captions[]={TEXT("复位"),TEXT("+"),TEXT("-")};
        for(int32 I=0;I<3;++I)
        {
            const FVector2D At=Controls+FVector2D(0,I*61);
            Box(At,FVector2D(52,52),FLinearColor::White,16,EdgeColor);
            const int32 Size=I==0?12:22;const auto Metrics=GHSTwinTypography::Measure(Captions[I],Font(Size));
            Text(At+FVector2D((52-Metrics.Size.X)*.5,Metrics.CenteredOriginY(52)),Captions[I],Size,C(TEXT("356BFA")));
        }
        return Layer;
    }
    const auto Header=FGHSTwinHeaderLayout::Calculate(ViewSize.X);
    Box(FVector2D::ZeroVector,FVector2D(ViewSize.X,Header.Height),C(TEXT("E8EDF5")));
    Box(FVector2D(10,7),FVector2D(ViewSize.X-20,Header.Height-14),FLinearColor::White,16,EdgeColor);
    if(!Cast<AGHSGlobePlayerController>(GetOwningPlayer()))
    {
        Box(Header.ReturnButtonPosition,Header.ReturnButtonSize,Pale,20);
        const auto Back=Header.ReturnButtonPosition+FVector2D(14,20);
        Line(Back,Back+FVector2D(6,-6),Blue,1.5);Line(Back,Back+FVector2D(6,6),Blue,1.5);Line(Back,Back+FVector2D(14,0),Blue,1.5);
        Caption(Header.ReturnButtonPosition+FVector2D(39,0),TEXT("返回仓库选择"),11,40,Blue);
    }
    if(Header.BrandPosition.Y<60) Line({190,21},{190,47},EdgeColor);
    Box(Header.BrandPosition,FVector2D(38,38),Pale,12);
    WarehouseIcon(Header.BrandPosition+FVector2D(9,9),1,Blue);
    Caption(Header.BrandPosition+FVector2D(51,0),WarehouseBrand+TEXT(" 仓库"),16,38,Ink);
    const FVector2D Address=Header.AddressPosition,Clock=Header.ClockPosition;
    if(Header.bSingleRow)
        Caption(Address,WarehouseStreet+TEXT(" · ")+WarehouseCity,11,38,Muted);
    else
    {
        Caption(Address,WarehouseStreet,11,22,Ink);
        Caption(Address+FVector2D(0,22),WarehouseCity,10,20,Muted);
    }
    const FVector2D ClockIcon=Clock+FVector2D(9,Header.ClockSize.Y*.5);
    Box(ClockIcon-FVector2D(8,8),FVector2D(16,16),FLinearColor::White,8,Muted,1.5);
    Line(ClockIcon,ClockIcon+FVector2D(0,-5),Muted,1.5);Line(ClockIcon,ClockIcon+FVector2D(4,2),Muted,1.5);
    const FString ClockLabel=TEXT("仓库当地时间");
    const auto& ClockFont=Font(Header.ClockFontSize);
    // A fixed reference line keeps both text runs on the same baseline as the seconds change.
    const auto ClockLine=GHSTwinTypography::Measure(TEXT("仓库当地时间 08:08:08"),ClockFont);
    const FVector2D ClockLabelAt=Clock+FVector2D(Header.ClockLabelInset,ClockLine.CenteredOriginY(Header.ClockSize.Y));
    const double TimeOffset=GHSTwinTypography::Measure(ClockLabel,ClockFont).Size.X+Header.ClockTextGap;
    Text(ClockLabelAt,ClockLabel,Header.ClockFontSize,Muted);
    Text(ClockLabelAt+FVector2D(TimeOffset,0),WarehouseClock.TimeText,Header.ClockFontSize,Ink);
    const auto Region=Header.RegionPosition;
    Box(Region,Header.RegionSize,FLinearColor::White,14,bWarehouseMenuOpen?Blue:EdgeColor);
    Box(Region+FVector2D(5,5),FVector2D(28,28),Pale,10);
    // Draw the region selector's three layers in its 18px icon slot.
    const FVector2D LayersAt=Region+FVector2D(12,12);
    const auto LayersGeometry=[&](float VerticalOffset)
    {
        return G.ToPaintGeometry(FVector2D(24,24),FSlateLayoutTransform(.75f,LayersAt+FVector2D(0,VerticalOffset)));
    };
    static const TArray<FVector2D> TopLayer={
        {12,2},{12.83,2.18},{21.4,6.08},{21.85,6.45},{22,7},{21.85,7.55},{21.4,7.92},
        {12.83,11.82},{12,12},{11.17,11.82},{2.6,7.92},{2.15,7.55},{2,7},{2.15,6.45},{2.6,6.08},{11.17,2.18},{12,2}
    };
    static const TArray<FVector2D> LowerLayer={
        {2,12},{2.15,12.55},{2.6,12.91},{11.17,16.82},{12,17},{12.83,16.82},{21.4,12.91},{21.85,12.55},{22,12}
    };
    FSlateDrawElement::MakeLines(Elements,++Layer,LayersGeometry(0),TopLayer,ESlateDrawEffect::None,Blue,true,1.5f);
    for(const float Offset:{0.f,3.75f})
        FSlateDrawElement::MakeLines(Elements,++Layer,LayersGeometry(Offset),LowerLayer,ESlateDrawEffect::None,Blue,true,1.5f);
    const FString Area=ActiveRegionId==TEXT("REGION:racks")?TEXT("货架区域"):ActiveRegionId==TEXT("REGION:floor")?TEXT("地堆区域"):TEXT("全部区域");
    Caption(Region+FVector2D(44,0),Area,12,38,Ink);
    if(UsesGHSScene())
    {
        const auto Chevron=Region+FVector2D(Header.RegionSize.X-25,17);
        Line(Chevron,Chevron+FVector2D(5,5),Muted,1.5);Line(Chevron+FVector2D(5,5),Chevron+FVector2D(10,0),Muted,1.5);
    }
    Box(Header.PanelButtonPosition,Header.PanelButtonSize,C(TEXT("F5F7FC")),19);
    const FVector2D PanelIcon=Header.PanelButtonPosition+FVector2D(15,11);
    Box(PanelIcon,FVector2D(17,16),FLinearColor::White,3,Ink,1.4);
    Line(PanelIcon+FVector2D(11,1),PanelIcon+FVector2D(11,15),Ink,1.4);
    Caption(Header.PanelButtonPosition+FVector2D(41,0),bPanelCollapsed?TEXT("展开面板"):TEXT("收起面板"),11,38,Ink);
    if(IsInteriorAvailable() && bSelectedScreenBoundsValid && Layout.IsScenePoint((SelectedScreenMin+SelectedScreenMax)*.5))
    {
        // Tick already projected the eight model corners for POI avoidance.
        FVector2D Min=SelectedScreenMin,Max=SelectedScreenMax;
        Min.X=FMath::Max(Min.X,8.);Min.Y=FMath::Max(Min.Y,Layout.HeaderHeight+8);Max.X=FMath::Min(Max.X,Layout.SceneSize.X-8);Max.Y=FMath::Min(Max.Y,Layout.ScenePosition.Y+Layout.SceneSize.Y-8);
        for(const float Width:{9.f,6.f}) for(int I=0;I<4;++I) {const FVector2D P(I&1?Max.X:Min.X,I&2?Max.Y:Min.Y);const FLinearColor CornerInk=Width>6?FLinearColor::White:Blue;Line(P,P+FVector2D(I&1?-28:28,0),CornerInk,Width);Line(P,P+FVector2D(0,I&2?-28:28),CornerInk,Width);}
    }
    DrawWarehousePOI();
    // Render stems beneath every card. A tag moved below its anchor connects
    // from the top edge; neither its stem nor its anchor may overwrite text.
    auto DrawPOIGlyph=[&](const FString& Kind,FVector2D IconAt,FLinearColor IconInk)
    {
        auto Path=[&](std::initializer_list<FVector2D> Points)
        { TArray<FVector2D> P; for(const auto& V:Points) P.Add(IconAt+V*.75); FSlateDrawElement::MakeLines(Elements,++Layer,G.ToPaintGeometry(),P,ESlateDrawEffect::None,IconInk,true,1.5f); };
        if(Kind==TEXT("agv"))
        {Path({{4,9},{20,9},{20,19},{4,19},{4,9}});Path({{8,9},{8,5},{16,5},{16,9}});Path({{12,5},{12,2}});Path({{1,12},{4,12}});Path({{20,12},{23,12}});Path({{9,12},{9,16}});Path({{15,12},{15,16}});}
        else if(Kind==TEXT("forklift") || Kind==TEXT("stacker"))
        {Path({{3,16},{3,10},{10,10},{10,16},{17,16},{17,2}});Path({{17,18},{23,18}});Path({{5,10},{5,5},{12,5},{12,13}});Path({{2,18},{4,20},{6,18},{4,16},{2,18}});Path({{11,18},{13,20},{15,18},{13,16},{11,18}});}
        else if(Kind==TEXT("truck"))
        {Path({{2,17},{2,4},{14,4},{14,17},{2,17}});Path({{14,9},{19,9},{22,13},{22,17},{14,17}});Path({{5,17},{5,20},{8,20},{8,17}});Path({{17,17},{17,20},{20,20},{20,17}});}
        else if(Kind==TEXT("charger"))
        {Path({{6,5},{10,9},{6,13},{2,9},{6,5}});Path({{8,3},{11,6}});Path({{3,8},{6,11}});Path({{8,11},{12,15},{9,19},{13,22}});Path({{17,2},{14,8},{20,8},{17,14}});}
        else if(Kind==TEXT("rack"))
        {Path({{2,3},{22,3},{22,22}});Path({{2,3},{2,22}});Path({{2,12},{22,12}});Path({{2,21},{22,21}});Path({{5,5},{10,5},{10,10},{5,10},{5,5}});Path({{14,14},{19,14},{19,19},{14,19},{14,14}});}
        else
        {Path({{3,7},{12,2},{21,7},{21,18},{12,23},{3,18},{3,7},{12,12},{21,7}});Path({{12,12},{12,23}});Path({{8,4},{17,9}});}
    };
    if(IsInteriorAvailable()) for(const int32 Index:VisibleLabels)
    {
        const FLabel& L=Labels[Index];
        if(Inside(L.Anchor,L.Position-FVector2D(2,2),L.Size+FVector2D(4,4))) continue;
        const FLinearColor Accent=L.Accent;
        const FVector2D Edge(FMath::Clamp(L.Anchor.X,L.Position.X,L.Position.X+L.Size.X),
            FMath::Clamp(L.Anchor.Y,L.Position.Y,L.Position.Y+L.Size.Y));
        Line(Edge,L.Anchor,(L.bRegion || L.bSelected?Blue:C(TEXT("AEBBCD"))).CopyWithNewOpacity(L.Opacity),2);
        FSlateDrawElement::MakeLines(Elements,++Layer,G.ToPaintGeometry(FVector2D(24,10),FSlateLayoutTransform(L.Anchor)),UnitAnchorEllipse(),ESlateDrawEffect::None,Accent.CopyWithNewOpacity(.55f*L.Opacity),true,1.f);
        Box(L.Anchor-FVector2D(3,3),FVector2D(6,6),Accent.CopyWithNewOpacity(L.Opacity),3);
    }
    if(IsInteriorAvailable()) for(const int32 Index:VisibleLabels)
    {
        const FLabel& L=Labels[Index];
        auto Fade=[&](FLinearColor Color){Color.A*=L.Opacity;return Color;};
        const FLinearColor Accent=L.Accent;
        const bool Fault=Accent==C(TEXT("B53743")),Warning=Accent==C(TEXT("92580D")),Running=Accent==C(TEXT("087B68"));
        const bool Neutral=L.Status==TEXT("offline") || L.State==TEXT("待接入") || L.State==TEXT("待机");
        const auto BadgeFill=C(Fault?TEXT("FFE6EB"):Warning?TEXT("FFF0D4"):Running?TEXT("EAF5EC"):Neutral?TEXT("EFF0F2"):TEXT("E0EAF8"));
        Box(L.Position+FVector2D(0,3),L.Size,Fade(FLinearColor(.03,.05,.08,.08)),15);
        Box(L.Position,L.Size,Fade(L.bSelected?C(TEXT("F0F5FF")):FLinearColor::White),15,Fade(L.bSelected || L.bHovered || L.bFollowing?Blue:EdgeColor),L.bSelected?2:1);
        Box(L.Position+FVector2D(6,6),FVector2D(33,33),Fade(L.bSelected?Blue:Neutral?C(TEXT("E9ECF0")):Pale),13);
        const FVector2D IconAt=L.Position+FVector2D(13,13);
        const FLinearColor IconInk=Fade(L.bSelected?FLinearColor::White:Neutral?Muted:Blue);
        DrawPOIGlyph(L.Kind,IconAt,IconInk);
        Text(L.Position+FVector2D(50,L.TitleMetrics.CenteredOriginY(L.Size.Y)),L.DisplayTitle,14,Fade(Ink));
        if(L.bRegion)
        {
            const FVector2D Arrow=L.Position+FVector2D(L.Size.X-24,17);
            Line(Arrow,Arrow+FVector2D(5,5),Fade(Blue),1.5);
            Line(Arrow+FVector2D(5,5),Arrow+FVector2D(0,10),Fade(Blue),1.5);
        }
        else
        {
            const FVector2D BadgeAt=L.Position+FVector2D(L.Size.X-L.BadgeWidth-8,(L.Size.Y-25)*.5);
            Box(BadgeAt,FVector2D(L.BadgeWidth,25),Fade(BadgeFill),12.5);
            Text(BadgeAt+FVector2D((L.BadgeWidth-L.StateMetrics.Size.X)*.5,L.StateMetrics.CenteredOriginY(25)),L.State,12,Fade(Accent));
        }
    }
    if(auto* Replay=ReplaySession();Replay && Replay->IsReplaying())
    {
        const FVector2D At=ReplayRoutePosition(Layout);
        Box(At,ReplayRouteSize,FLinearColor::White,14);
        const FVector2D IconAt=At+FVector2D(12,13);
        Line(IconAt+FVector2D(1,12),IconAt+FVector2D(6,5),Muted,1.5);
        Line(IconAt+FVector2D(6,5),IconAt+FVector2D(10,10),Muted,1.5);
        Line(IconAt+FVector2D(10,10),IconAt+FVector2D(15,2),Muted,1.5);
        Caption(At+FVector2D(34,0),TEXT("剩余路线"),11,42,Ink);
        const TCHAR* LabelsForModes[]={TEXT("全部"),TEXT("仅选中"),TEXT("关闭")};
        for(int32 I=0;I<UE_ARRAY_COUNT(ReplayRouteButtons);++I)
        {
            const FVector2D B=ReplayRouteButtons[I],ButtonAt=At+FVector2D(B.X,6);
            const bool bSelected=Replay->GetTrailMode()==ReplayRouteModes[I];
            if(bSelected) Box(ButtonAt,FVector2D(B.Y,30),Pale,9);
            const double TextWidth=GHSTwinTypography::Measure(LabelsForModes[I],Font(11)).Size.X;
            Caption(ButtonAt+FVector2D((B.Y-TextWidth)*.5,0),LabelsForModes[I],11,30,bSelected?Blue:Muted);
        }
    }
    if(DeviceHover.Motion.Opacity()>0)
        if(const auto* Device=HoveredDeviceLabel())
        {
            DrawOpacity=DeviceHover.Motion.Opacity();
            const FLinearColor Accent=Device->Accent.CopyWithNewOpacity(DrawOpacity);
            const FVector2D At=DeviceHover.Card,Size=DeviceHover.Size;
            const double W=(Size.X-40.)*.5;
            Box(At+FVector2D(0,3),Size,FLinearColor(.03,.05,.08,.10),15);
            Box(At,Size,FLinearColor::White,15,EdgeColor);
            Box(At+FVector2D(16,16),{38,38},Pale,12);
            DrawPOIGlyph(Device->Kind,At+FVector2D(26,26),Blue.CopyWithNewOpacity(DrawOpacity));
            Caption(At+FVector2D(67,10),Device->Id,15,29,Ink);
            if(const auto* Type=DeviceTypeLabel(Device->Kind)) Caption(At+FVector2D(67,39),*Type,11,21,Muted);
            const bool bActive=Device->Status==TEXT("running") || Device->Status==TEXT("charging");
            const FLinearColor BadgeFill=C(bActive?TEXT("EAF5EC"):Device->Status==TEXT("warning")?TEXT("FFF0D4"):Device->Status==TEXT("fault")?TEXT("FFE6EB"):TEXT("EFF0F2"));
            const FVector2D StatusAt=At+FVector2D(Size.X-88,19);
            Box(StatusAt,{70,26},BadgeFill,13);
            const double StatusWidth=GHSTwinTypography::Measure(Device->State,Font(11)).Size.X;
            const double StateX=(70.-StatusWidth-15.)*.5;
            const FVector2D Pulse=StatusAt+FVector2D(StateX,13);
            Line(Pulse,Pulse+FVector2D(3,0),Accent,1.4);
            Line(Pulse+FVector2D(3,0),Pulse+FVector2D(5,-4),Accent,1.4);
            Line(Pulse+FVector2D(5,-4),Pulse+FVector2D(8,4),Accent,1.4);
            Line(Pulse+FVector2D(8,4),Pulse+FVector2D(10,0),Accent,1.4);
            Caption(StatusAt+FVector2D(StateX+15,0),Device->State,11,26,Device->Accent);
            Line(At+FVector2D(16,73),At+FVector2D(Size.X-16,73),EdgeColor.CopyWithNewOpacity(DrawOpacity),1);
            for(int32 I=0;I<2;++I)
            {
                const FVector2D ButtonAt=At+FVector2D(15+(W+10)*I,100);
                const FString Label=I==0?TEXT("查看详情"):TEXT("定位设备");
                Box(ButtonAt,{W,40},I==0?Blue:C(TEXT("F1F5FC")),20);
                const double LabelWidth=GHSTwinTypography::Measure(Label,Font(12)).Size.X;
                const double LabelX=(W-LabelWidth+(I==1?24.:0.))*.5;
                if(I==1)
                {
                    const FVector2D Pin=ButtonAt+FVector2D(LabelX-17,20);
                    Box(Pin-FVector2D(5,5),{10,10},FLinearColor::Transparent,5,Blue,1.3f);
                    for(const FVector2D Axis : {FVector2D(1,0),FVector2D(0,1)})
                    {
                        Line(Pin+Axis*5,Pin+Axis*8,Blue.CopyWithNewOpacity(DrawOpacity),1.4);
                        Line(Pin-Axis*5,Pin-Axis*8,Blue.CopyWithNewOpacity(DrawOpacity),1.4);
                    }
                }
                Caption(ButtonAt+FVector2D(LabelX,0),Label,12,40,I==0?FLinearColor::White:Blue);
            }
            DrawOpacity=1.f;
        }
    if(WarehouseMenuProgress>0)
    {
        DrawOpacity=WarehouseMenuProgress*WarehouseMenuProgress*(3-2*WarehouseMenuProgress);
        const FVector2D At=Header.RegionMenuPosition()-FVector2D(0,8*(1-DrawOpacity));
        Box(At,WarehouseMenuSize,FLinearColor::White,15,EdgeColor);
        const TCHAR* Areas[]={TEXT("全部区域"),TEXT("货架区域"),TEXT("地堆区域")};
        for(int32 I=0;I<3;++I)
        {
            const FVector2D Row=At+FVector2D(6,6+40*I);
            if(Area==Areas[I]) Box(Row,FVector2D(WarehouseMenuSize.X-12,40),Pale,10);
            Caption(Row+FVector2D(10,0),Areas[I],12,40,Area==Areas[I]?Blue:Ink);
        }
    }
    if(SearchMenuProgress>0 && !bSearchIsRemote && IsSceneSearchVisible() && !SearchQuery.TrimStartAndEnd().IsEmpty())
    {
        DrawOpacity=SearchMenuProgress*SearchMenuProgress*(3-2*SearchMenuProgress);
        const auto Drop=SearchLayout();const FVector2D At=Drop.Position-FVector2D(0,8*(1-DrawOpacity));
        Box(At,Drop.Size,FLinearColor::White,12,C(TEXT("DFE7F2")));
        Text(At+FVector2D(16,10),FString::Printf(TEXT("GHS · 匹配结果（%d）"),SearchTotal),11,C(TEXT("5B6C82")));
        for(int32 I=0;I<Drop.VisibleRows;++I)
        {
            const int32 Index=SearchFirstVisible+I;if(!SearchResults.IsValidIndex(Index)) break;
            const auto& R=SearchResults[Index];const FVector2D RowAt=At+FVector2D(8,Drop.HeaderHeight+I*Drop.RowHeight);
            if(Index==SearchIndex) Box(RowAt,FVector2D(Drop.Size.X-16,Drop.RowHeight-4),C(TEXT("EDF3FF")),12);
            Text(RowAt+FVector2D(12,6),R.Title.Left(14),13,C(TEXT("25364B")));
            Text(RowAt+FVector2D(12,33),(R.Type+TEXT(" · ")+R.Location).Left(24),10,C(TEXT("5B6C82")));
            Text(RowAt+FVector2D(Drop.Size.X-86,7),R.Status,11,C(TEXT("356BFA")));
        }
        if(SearchResults.IsEmpty()) Text(At+FVector2D(16,52),TEXT("GHS 中未找到匹配设备或物料"),12,C(TEXT("5B6C82")));
    }
    DrawOpacity=1;
    return Layer;
}
