#if WITH_DEV_AUTOMATION_TESTS

#include "../GHSWarehouseCameraPawn.h"
#include "../GHSWarehousePlayerController.h"
#include "../GHSWarehouseExperience.h"
#include "GameFramework/PlayerInput.h"
#include "Camera/CameraComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "SceneView.h"
#include "SceneViewExtension.h"
#include "GHSAutomationTestFlags.h"

namespace GHSCameraFocusTests
{
    constexpr auto Flags = GHSAutomationTests::ApplicationContextMask | EAutomationTestFlags::ProductFilter;
    struct FFixture
    {
        UWorld* World = nullptr;
        AGHSWarehouseCameraPawn* Camera = nullptr;
        FFixture()
        {
            World = UWorld::CreateWorld(EWorldType::Game, false);
            if (!World || !GEngine) return;
            // Use the normal game-world initialization, without an editor or OS viewport.
            GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
            World->InitializeActorsForPlay(FURL());
            Camera = World->SpawnActor<AGHSWarehouseCameraPawn>();
            if (Camera) Camera->ResetOverview(true);
        }
        ~FFixture()
        {
            if (!World) return;
            if (GEngine) GEngine->DestroyWorldContext(World);
            World->DestroyWorld(false);
        }
        void Tick(float Seconds)
        {
            Camera->LastDeltaTime = Seconds;
            Camera->Tick(Seconds);
            Camera->SpringArmComponent->TickComponent(Seconds, LEVELTICK_All, nullptr);
        }
        void Settle()
        {
            for (int I = 0; I < 180; ++I) Tick(1.f / 60.f);
        }
        FVector CameraPosition() const
        {
            return Camera->GetActorLocation() + Camera->SpringArmComponent->TargetOffset
                + Camera->GetActorRotation().RotateVector(Camera->SpringArmComponent->SocketOffset
                    - FVector(Camera->SpringArmComponent->TargetArmLength, 0, 0));
        }
        FVector2D Project(FVector Point, FVector2D Size) const
        {
            const FVector Relative = Camera->WarehouseCamera->GetComponentRotation().UnrotateVector(
                Point-Camera->WarehouseCamera->GetComponentLocation());
            const double FocalLength = Size.X / (2. * FMath::Tan(FMath::DegreesToRadians(Camera->WarehouseCamera->FieldOfView * .5)));
            return FVector2D(Size.X * .5 + Relative.Y * FocalLength / Relative.X,
                Size.Y * .5 - Relative.Z * FocalLength / Relative.X);
        }
    };
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSCameraModelPivot,
    "GHS.WarehouseCamera.Focus.ModelCenterAndFramingSurviveOrbitAndZoom", GHSCameraFocusTests::Flags)
bool FGHSCameraModelPivot::RunTest(const FString&)
{
    using namespace GHSCameraFocusTests;
    FFixture F;
    if (!TestNotNull(TEXT("Camera fixture"), F.Camera)) return false;
    const FVector Target(1200, -3400, 420);
    for (const FVector2D Size : {FVector2D(1920,1080), FVector2D(600,900)})
    {
        const FVector2D Centre = Size.X > 900 ? FVector2D(720,572) : FVector2D(300,242);
        F.Camera->FocusOnTarget(Target, 3200, FRotator(-40,95,0), Size, Centre);
        F.Settle();
        TestTrue(TEXT("Elevated model center is the physical orbit pivot"), F.Camera->GetActorLocation().Equals(Target,.01));
        TestTrue(TEXT("Model center lands on usable scene center"), F.Project(Target,Size).Equals(Centre,.5));
        F.Camera->OrbitPixels(FVector2D(280,-70));
        F.Settle();
        TestTrue(TEXT("Orbit keeps the actual model center"), F.Camera->GetActorLocation().Equals(Target,.01));
        TestTrue(TEXT("Orbit does not shift projected model center"), F.Project(Target,Size).Equals(Centre,.5));
        F.Camera->ZoomSteps(4);
        F.Settle();
        TestTrue(TEXT("Zoom keeps model center at scene center"), F.Project(Target,Size).Equals(Centre,.5));
    }
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSCameraPoseEase,
    "GHS.WarehouseCamera.Focus.UnifiedEaseAndInterruption", GHSCameraFocusTests::Flags)
bool FGHSCameraPoseEase::RunTest(const FString&)
{
    using namespace GHSCameraFocusTests;
    FFixture F;
    if (!TestNotNull(TEXT("Camera fixture"), F.Camera)) return false;
    const FVector Start = F.Camera->GetActorLocation(), Target(5000,-2000,600);
    const FVector CameraStart = F.CameraPosition();
    F.Camera->FocusOnTarget(Target, 2600, FRotator(-55,170,0), FVector2D(1920,1080), FVector2D(720,572), 1.f);
    TestTrue(TEXT("Starting a transition does not teleport the camera"), F.CameraPosition().Equals(CameraStart,.001));
    F.Tick(.05f);
    const double FirstTravel = (F.Camera->GetActorLocation()-Start).Length();
    TestTrue(TEXT("Transition starts with low velocity"), FirstTravel < (Target-Start).Length()*.005);
    for (int I=0; I<9; ++I) F.Tick(.05f);
    TestTrue(TEXT("Pivot reaches halfway at the shared ease midpoint"), F.Camera->GetActorLocation().Equals((Start+Target)*.5,.1));
    TestTrue(TEXT("Zoom shares the same transition clock"), FMath::IsNearlyEqual(F.Camera->SpringArmComponent->TargetArmLength,(F.Camera->OverviewDistance+2600)*.5f,.1f));
    for (int I=0; I<9; ++I) F.Tick(.05f);
    const FVector NearEnd=F.Camera->GetActorLocation();
    F.Tick(.05f);
    TestTrue(TEXT("Transition ends with low velocity"),(F.Camera->GetActorLocation()-NearEnd).Length()<(Target-Start).Length()*.005);
    TestFalse(TEXT("All channels finish together at the specified duration"),F.Camera->IsPoseTransitionActive());
    TestTrue(TEXT("Flight arrives exactly at the model center"),F.Camera->GetActorLocation().Equals(Target,.01));
    F.Camera->FocusOnTarget(FVector(1000,1000,300),3200,FRotator(-40,-160,0),FVector2D(1920,1080),FVector2D(720,572));
    F.Tick(.2f);
    const FVector Interrupted = F.CameraPosition();
    F.Camera->FocusOnTarget(FVector(-2200,4000,200), 4000, FRotator(-35,-170,0), FVector2D(1920,1080), FVector2D(720,572));
    TestTrue(TEXT("Retarget begins at the current actual camera pose"), F.CameraPosition().Equals(Interrupted,.001));
    F.Tick(.15f);
    const FVector BeforeCancel = F.CameraPosition();
    F.Camera->CancelPoseTransition();
    TestFalse(TEXT("Cancel stops the shared transition"), F.Camera->IsPoseTransitionActive());
    TestTrue(TEXT("Cancel does not jump to a stale target"), F.CameraPosition().Equals(BeforeCancel,.001));
    const FVector CancelledPivot = F.Camera->GetActorLocation();
    F.Settle();
    TestTrue(TEXT("Cancelled flight does not resume in later ticks"), F.Camera->GetActorLocation().Equals(CancelledPivot,.001));
    F.Camera->FocusOnTarget(Target,2600,FRotator(-55,170,0),FVector2D(1920,1080),FVector2D(720,572));
    F.Tick(.2f);
    F.Camera->OrbitPixels(FVector2D(15,0));
    TestFalse(TEXT("User orbit interrupts automatic flight"), F.Camera->IsPoseTransitionActive());
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSCameraGroundReturn,
    "GHS.WarehouseCamera.Focus.GroundPanAndLegacyResetPreserveContract", GHSCameraFocusTests::Flags)
bool FGHSCameraGroundReturn::RunTest(const FString&)
{
    using namespace GHSCameraFocusTests;
    FFixture F;
    if (!TestNotNull(TEXT("Camera fixture"), F.Camera)) return false;
    F.Camera->FocusOnTarget(FVector(1200,-3400,800),3200,FRotator(-40,95,0),FVector2D(600,900),FVector2D(300,242));
    F.Settle();
    const FVector Before = F.CameraPosition();
    F.Camera->PrepareForGroundPan();
    TestTrue(TEXT("Changing to ground pan preserves the visible camera position"), F.CameraPosition().Equals(Before,.05));
    TestTrue(TEXT("Map drag returns pivot to warehouse ground"), FMath::IsNearlyZero(F.Camera->GetActorLocation().Z,.01));
    TestFalse(TEXT("Ground drag exits object pivot mode"), F.Camera->UsesObjectPivot());
    F.Camera->PanPixels(FVector2D(10,5),600);
    F.Settle();
    TestTrue(TEXT("Ground pan still stays on the ground"), FMath::IsNearlyZero(F.Camera->GetActorLocation().Z,.01));
    F.Camera->ResetOverview(true);
    TestTrue(TEXT("Legacy overview position remains unchanged"), F.Camera->GetActorLocation().Equals(F.Camera->OverviewCenter,.01));
    TestTrue(TEXT("Legacy overview clears framing offset"), F.Camera->SpringArmComponent->SocketOffset.IsNearlyZero(.001));
    TestTrue(TEXT("Legacy target offset remains zero"), F.Camera->SpringArmComponent->TargetOffset.IsNearlyZero(.001));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSCameraExternalGroundReturn,
    "GHS.WarehouseCamera.Focus.ExternalTargetGroundDragCannotClampOrExpandOutwards", GHSCameraFocusTests::Flags)
bool FGHSCameraExternalGroundReturn::RunTest(const FString&)
{
    using namespace GHSCameraFocusTests;
    FFixture F;
    if (!TestNotNull(TEXT("Camera fixture"), F.Camera)) return false;
    const FVector2D Viewport(1920,1080), Center(960,540);
    F.Camera->FocusOnTarget(FVector(40000,0,800),3200,FRotator(-40,0,0),Viewport,Center,0);
    const FVector Before=F.CameraPosition();
    F.Camera->PrepareForGroundPan();
    F.Camera->FreezeCurrentPose();
    TestTrue(TEXT("Pressing RMB outside normal pan bounds preserves the camera"),F.CameraPosition().Equals(Before,.05));
    const FVector Ground=F.Camera->GetActorLocation();
    TestTrue(TEXT("Regression fixture lands outside the nominal X boundary"),Ground.X>F.Camera->OverviewCenter.X+F.Camera->MaximumPan.X+10000);
    // The precise-drag plugin calls this setter even for a zero cursor delta.
    F.Camera->SetDesiredLocation(Ground,true);
    F.Tick(1.f/60.f);
    TestTrue(TEXT("First zero-delta precise-drag tick does not snap to normal bounds"),F.Camera->GetActorLocation().Equals(Ground,.05));
    TestTrue(TEXT("Zero-delta tick preserves visible camera"),F.CameraPosition().Equals(Before,.05));
    F.Camera->SetDesiredLocation(Ground+FVector(1000,0,0),true);
    TestTrue(TEXT("Temporary recovery bounds prohibit further outward travel"),F.Camera->GetActorLocation().Equals(Ground,.05));
    const FVector Inward=Ground-FVector(1000,0,0);
    F.Camera->SetDesiredLocation(Inward,true);
    F.Tick(1.f/60.f);
    TestTrue(TEXT("Camera can move inward smoothly from an exterior target"),F.Camera->GetActorLocation().Equals(Inward,.05));
    F.Camera->SetDesiredLocation(Ground,true);
    TestTrue(TEXT("Recovery boundary tightens rather than reopening the exterior range"),F.Camera->GetActorLocation().Equals(Inward,.05));
    TestTrue(TEXT("Other axes retain normal bounded pan range"),FMath::IsNearlyEqual(F.Camera->MaximumLocation.Y,F.Camera->OverviewCenter.Y+F.Camera->MaximumPan.Y,.01));

    F.Camera->FocusOnTarget(FVector(0,0,12000),95000,FRotator(-15,0,0),Viewport,Center,0);
    const FVector HighBefore=F.CameraPosition();
    F.Camera->PrepareForGroundPan();
    TestTrue(TEXT("Ground conversion may require an arm longer than normal navigation"),F.Camera->SpringArmComponent->TargetArmLength>F.Camera->MaximumZoom);
    const float ExtendedZoom=F.Camera->SpringArmComponent->TargetArmLength;
    F.Camera->FreezeCurrentPose();
    F.Camera->SetDesiredLocation(F.Camera->GetActorLocation(),true);
    F.Tick(1.f/60.f);
    TestTrue(TEXT("Ground press and first tick do not clamp preserved arm length"),FMath::IsNearlyEqual(F.Camera->SpringArmComponent->TargetArmLength,ExtendedZoom,.1f));
    TestTrue(TEXT("High exterior target can begin ground drag without moving the view"),F.CameraPosition().Equals(HighBefore,.1));
    F.Camera->ResetOverview(true);
    TestTrue(TEXT("Reset restores the original pan boundary"),FMath::IsNearlyEqual(F.Camera->MaximumLocation.X,F.Camera->OverviewCenter.X+F.Camera->MaximumPan.X,.01));
    TestTrue(TEXT("Reset restores the original zoom"),FMath::IsNearlyEqual(F.Camera->SpringArmComponent->TargetArmLength,F.Camera->OverviewDistance,.01f));
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSCameraGlobeNavigation,
    "GHS.WarehouseCamera.Focus.HighAltitudeOrbitZoomAndReset", GHSCameraFocusTests::Flags)
bool FGHSCameraGlobeNavigation::RunTest(const FString&)
{
    using namespace GHSCameraFocusTests;
    FFixture F;
    if(!TestNotNull(TEXT("Camera fixture"),F.Camera))return false;
    const FVector GlobeCenter(0,0,300000);
    const FVector2D Viewport(1672,941),SceneCenter(653.49,479.76);
    const FRotator HomeRotation(-32,-96,0);
    F.Camera->WarehouseCamera->FieldOfView=20;
    F.Camera->MinimumPitch=-80;F.Camera->MaximumPitch=80;
    F.Camera->MinimumZoom=11200;F.Camera->MaximumZoom=200000;
    F.Camera->SetObjectOrbitNavigationEnabled(true);
    F.Camera->FocusOnTarget(GlobeCenter,120000,HomeRotation,Viewport,SceneCenter,0);
    F.Tick(1.f/60.f);
    for(const float Direction:{1.f,-1.f})
    {
        for(int32 I=0;I<90;++I)
        {
            F.Camera->ZoomSteps(Direction);
            F.Camera->OrbitPixels(FVector2D(17,Direction*-9));
            F.Tick(1.f/60.f);
            TestTrue(TEXT("Wheel plus orbit retains the high-altitude pivot"),F.Camera->GetActorLocation().Equals(GlobeCenter,.01));
            TestTrue(TEXT("Actual framed center stays in the same screen position during lag"),F.Project(GlobeCenter,Viewport).Equals(SceneCenter,.5));
            TestTrue(TEXT("Rendered camera remains outside the Earth"),FVector::Dist(F.Camera->WarehouseCamera->GetComponentLocation(),GlobeCenter)>10000);
        }
        F.Settle();
        TestTrue(TEXT("Repeated wheel input reaches the configured limit without wraparound"),
            FMath::IsNearlyEqual(F.Camera->DesiredZoom,Direction>0?F.Camera->MinimumZoom:F.Camera->MaximumZoom,.1f));
    }
    const FVector BeforeReset=F.CameraPosition();
    const FRotator BeforeResetRotation=F.Camera->GetActorRotation();
    F.Camera->FocusOnTarget(GlobeCenter,120000,HomeRotation,Viewport,SceneCenter,1.6f);
    TestTrue(TEXT("Home begins at the current actual position"),F.CameraPosition().Equals(BeforeReset,.001));
    TestTrue(TEXT("Home begins at the current actual rotation"),F.Camera->GetActorRotation().Equals(BeforeResetRotation,.001));
    F.Tick(.2f);
    const FVector Interrupted=F.CameraPosition();
    F.Camera->OrbitPixels(FVector2D(12,-4));
    TestTrue(TEXT("Orbit interrupts home without moving the rendered camera immediately"),F.CameraPosition().Equals(Interrupted,.001));
    F.Camera->FocusOnTarget(GlobeCenter,120000,HomeRotation,Viewport,SceneCenter,.85f);
    F.Settle();
    TestTrue(TEXT("Repeated home restores the requested orientation"),F.Camera->GetActorRotation().Equals(HomeRotation,.01));
    TestTrue(TEXT("Repeated home restores the globe distance"),FMath::IsNearlyEqual(F.Camera->SpringArmComponent->TargetArmLength,120000.f,.1f));
    TestTrue(TEXT("Repeated home restores framing at high altitude"),F.Project(GlobeCenter,Viewport).Equals(SceneCenter,.5));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSCameraOrbitNavigationMode,
    "GHS.WarehouseCamera.Focus.OrbitModeRejectsGroundPan", GHSCameraFocusTests::Flags)
bool FGHSCameraOrbitNavigationMode::RunTest(const FString&)
{
    using namespace GHSCameraFocusTests;
    FFixture F;
    if(!TestNotNull(TEXT("Camera fixture"),F.Camera))return false;
    const FVector GlobeCenter(0,0,300000);
    F.Camera->FocusOnTarget(GlobeCenter,90000,FRotator(-32,-96,0),FVector2D(1672,941),FVector2D(650,480),0);
    F.Camera->SetObjectOrbitNavigationEnabled(true);
    const FVector Before=F.CameraPosition();
    F.Camera->PrepareForGroundPan();F.Camera->PanPixels(FVector2D(100,200),1672);F.Settle();
    TestTrue(TEXT("Explicit orbital navigation rejects accidental ground conversion"),F.Camera->GetActorLocation().Equals(GlobeCenter,.01));
    TestTrue(TEXT("Rejected ground pan leaves the visible pose unchanged"),F.CameraPosition().Equals(Before,.01));
    TestTrue(TEXT("Orbital navigation retains the object pivot"),F.Camera->UsesObjectPivot());
    F.Camera->SetObjectOrbitNavigationEnabled(false);
    F.Camera->ResetOverview(true);
    F.Camera->PanPixels(FVector2D(100,20),1672);F.Settle();
    TestTrue(TEXT("Leaving orbital navigation restores normal warehouse ground pan"),FMath::IsNearlyZero(F.Camera->GetActorLocation().Z,.01));
    TestFalse(TEXT("Warehouse pan still moves away from overview"),F.Camera->GetActorLocation().Equals(F.Camera->OverviewCenter,.01));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSCameraExplicitFlightDuration,
    "GHS.WarehouseCamera.Focus.ExplicitLongDurationAndCurrentPose", GHSCameraFocusTests::Flags)
bool FGHSCameraExplicitFlightDuration::RunTest(const FString&)
{
    using namespace GHSCameraFocusTests;
    FFixture F;
    if(!TestNotNull(TEXT("Camera fixture"),F.Camera))return false;
    F.Camera->OrbitPixels(FVector2D(300,20));F.Camera->ZoomSteps(3);F.Tick(.05f);
    const FVector StartPivot=F.Camera->GetActorLocation(),StartCamera=F.CameraPosition();
    const FRotator StartRotation=F.Camera->GetActorRotation();
    const float StartDistance=F.Camera->SpringArmComponent->TargetArmLength;
    const FVector Target(1200,-900,800);
    F.Camera->FocusOnTarget(Target,3200,FRotator(-40,95,0),FVector2D(1920,1080),FVector2D(720,572),2.f);
    TestTrue(TEXT("Entry starts at the current visible pose while manual lag is unfinished"),F.CameraPosition().Equals(StartCamera,.001));
    TestTrue(TEXT("Entry does not jump to the unfinished manual rotation"),F.Camera->GetActorRotation().Equals(StartRotation,.001));
    for(int32 I=0;I<60;++I)F.Tick(1.f/60.f);
    TestTrue(TEXT("A two-second flight is still active after one second"),F.Camera->IsPoseTransitionActive());
    TestTrue(TEXT("A two-second flight reaches its pivot midpoint after one second"),F.Camera->GetActorLocation().Equals((StartPivot+Target)*.5,.1));
    TestTrue(TEXT("Long flight distance starts from actual lagged arm length"),FMath::IsNearlyEqual(F.Camera->SpringArmComponent->TargetArmLength,(StartDistance+3200)*.5f,.2f));
    F.Settle();
    TestFalse(TEXT("Long flight eventually finishes"),F.Camera->IsPoseTransitionActive());
    TestTrue(TEXT("Long flight arrives at its object center"),F.Camera->GetActorLocation().Equals(Target,.01));
    F.Camera->FocusOnTarget(Target+FVector(300,0,0),3400,FRotator(-35,100,0),FVector2D(1920,1080),FVector2D(720,572),.1f);
    F.Tick(.1f);
    TestFalse(TEXT("Explicit short flights are not expanded to 0.7 seconds"),F.Camera->IsPoseTransitionActive());
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSCameraSiteOverview,
    "GHS.WarehouseCamera.Focus.SiteSpecificOverviewSharesNavigation", GHSCameraFocusTests::Flags)
bool FGHSCameraSiteOverview::RunTest(const FString&)
{
    GHSCameraFocusTests::FFixture F;
    if(!TestNotNull(TEXT("Camera fixture"),F.Camera)) return false;
    auto* Controller=F.World->SpawnActor<AGHSWarehousePlayerController>();
    if(!TestNotNull(TEXT("Shared warehouse controller"),Controller)) return false;
    Controller->PlayerInput=NewObject<UPlayerInput>(Controller);Controller->Possess(F.Camera);
    FGHSGlobeWarehouse Definition;Definition.RuntimeProfile=TEXT("generic");
    Definition.EntryPivot=FVector(9410.439688,3040.512713,0);Definition.EntryDistance=58029.207224f;
    Definition.EntryRotation=FRotator(-40.561438,-112.838687,0);
    const auto Experience=IGHSWarehouseExperience::Create(Definition);
    if(!TestTrue(TEXT("Site adapter exists"),bool(Experience))) return false;
    // Deliberately emulate previous destination overrides: Enter restores the GHS controls.
    F.Camera->OrbitDegreesPerPixel=.8f;F.Camera->WheelZoomExponent=.4f;F.Camera->MaximumPan=FVector2D(1,1);
    Experience->Enter(*Controller,FVector2D(1920,1080));
    const auto* Default=GetDefault<AGHSWarehouseCameraPawn>();
    TestEqual(TEXT("Site keeps GHS orbit sensitivity"),F.Camera->OrbitDegreesPerPixel,Default->OrbitDegreesPerPixel);
    TestEqual(TEXT("Site keeps GHS wheel behavior"),F.Camera->WheelZoomExponent,Default->WheelZoomExponent);
    TestTrue(TEXT("Pan restrictions are site-relative with GHS extents"),F.Camera->MaximumPan.Equals(Default->MaximumPan));
    F.Camera->ResetOverview(true);
    const auto Initial=F.Camera->CaptureReplayPose();
    F.Camera->OrbitPixels(FVector2D(80,20));F.Camera->ZoomSteps(2);F.Settle();
    TestFalse(TEXT("Shared orbit changes site heading"),F.Camera->GetActorRotation().Equals(Initial.Rotation,.1));
    TestTrue(TEXT("Shared wheel zoom moves toward the site"),F.Camera->SpringArmComponent->TargetArmLength<Initial.Distance);
    F.Camera->PanPixels(FVector2D(70,30),1920);F.Settle();
    TestFalse(TEXT("Ground pan moves the local pivot"),F.Camera->GetActorLocation().Equals(Definition.EntryPivot,1));
    TestEqual(TEXT("Ground navigation remains on the local floor"),F.Camera->GetActorLocation().Z,0.);
    F.Camera->ResetOverview(true);
    TestTrue(TEXT("Home returns to this site's entry pivot, never GHS coordinates"),F.Camera->GetActorLocation().Equals(Definition.EntryPivot,.01));
    TestTrue(TEXT("Home restores this site's heading and pitch"),F.Camera->GetActorRotation().Equals(Definition.EntryRotation,.01));
    TestNearlyEqual(TEXT("Home restores this site's distance"),F.Camera->SpringArmComponent->TargetArmLength,Definition.EntryDistance,.1f);
    TestFalse(TEXT("Home exits object-centered orbit"),F.Camera->UsesObjectPivot());
    Experience->Exit(*Controller);Controller->UnPossess();return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSCameraOrthographicPlan,
    "GHS.WarehouseCamera.Plan.RealProjectionFrameFocusAndRestore", GHSCameraFocusTests::Flags)
bool FGHSCameraOrthographicPlan::RunTest(const FString&)
{
    GHSCameraFocusTests::FFixture F;
    auto* Camera=F.Camera;
    if(!TestNotNull(TEXT("Camera"),Camera))return false;
    const FBox Roof(FVector(-20100,-4500,800),FVector(24000,5600,1450));
    const FVector2D View(1920,1080),Start(0,84),Size(1360,996),Center=Start+Size*.5;
    Camera->FocusOnTarget(FVector(240,520,740),4200,FRotator(-42,164,0),View,Center,0);
    F.Settle();
    const auto Before=Camera->CaptureReplayPose();
    Camera->SetPlanView(true,Roof,View,Start,Size);
    F.Settle();
    TestTrue(TEXT("The camera renders a real orthographic plan"),Camera->IsPlanView());
    auto Project=[&](const FVector& Point)
    {
        FMinimalViewInfo Info;
        Camera->CalcCamera(0.f,Info);
        // APlayerCameraManager does this after the pawn returns its final view.
        Info.SetCameraToViewTarget(Camera->GetActorLocation());
        FSceneViewProjectionData Projection;
        const FIntRect Rect(0,0,1920,1080);
        Projection.SetViewRectangle(Rect);
        Projection.ViewOrigin=Info.Location;
        Projection.ViewRotationMatrix=FInverseRotationMatrix(Info.Rotation)*FMatrix(
            FPlane(0,0,1,0),FPlane(1,0,0,0),FPlane(0,1,0,0),FPlane(0,0,0,1));
        FMinimalViewInfo::CalculateProjectionMatrixGivenViewRectangle(Info,AspectRatio_MaintainXFOV,Rect,Projection);
        FVector2D Screen;
        FSceneView::ProjectWorldToScreen(Point,Rect,Projection.ComputeViewProjectionMatrix(),Screen);
        return Screen;
    };
    TestTrue(TEXT("Warehouse center is in the free scene"),Project(Roof.GetCenter()).Equals(Center,1));
    const FBox2D Visible(Start,Start+Size);
    for(int I=0;I<4;++I)
    {
        const FVector Corner(I&1?Roof.Min.X:Roof.Max.X,I&2?Roof.Min.Y:Roof.Max.Y,0);
        TestTrue(TEXT("Every warehouse corner fits the scene"),Visible.IsInside(Project(Corner)));
        TestTrue(TEXT("Rack and roof heights project to the same XY"),Project(Corner).Equals(Project(Corner+FVector(0,0,1450)),.1));
    }
    const auto Plan=Camera->CaptureReplayPose();
    const float Width=Camera->WarehouseCamera->OrthoWidth;
    Camera->OrbitPixels(FVector2D(30,60));
    Camera->ZoomSteps(2);F.Settle();
    TestTrue(TEXT("Zoom changes orthographic width"),Camera->WarehouseCamera->OrthoWidth<Width);
    Camera->PanPixels(FVector2D(45,20),1920);F.Settle();
    TestTrue(TEXT("Plan drag matches requested screen displacement"),Project(Roof.GetCenter()).Equals(Center+FVector2D(45,20),1));
    const FVector Object(800,600,400);
    Camera->FocusOnTarget(Object,2300,FRotator(-23,40,0),View,Center,.15f);F.Settle();
    TestTrue(TEXT("Focus remains perpendicular"),Camera->WarehouseCamera->GetForwardVector().Equals(FVector::DownVector,.001));
    TestTrue(TEXT("Selected model stays in the free scene"),Project(Object).Equals(Center,1));
    Camera->RestoreReplayPose(Plan);F.Settle();
    TestTrue(TEXT("Replay restores original plan"),Camera->IsPlanView()&&Project(Roof.GetCenter()).Equals(Center,1));
    TestNearlyEqual(TEXT("Replay restores plan scale"),Camera->WarehouseCamera->OrthoWidth,Width,.1f);
    for(float ZoomSteps:{100.f,-100.f})
    {
        Camera->ZoomSteps(ZoomSteps);F.Settle();
        FMinimalViewInfo Info;
        Camera->CalcCamera(0.f,Info);
        TestTrue(TEXT("Zoom keeps the highest roof and ground inside the depth range"),
            Info.Location.Z-Roof.Max.Z>Info.OrthoNearClipPlane && Info.Location.Z<Info.OrthoFarClipPlane);
        TestTrue(TEXT("Overview near plane does not pull the rendering origin toward the floor"),Info.OrthoNearClipPlane<=0.f);
    }
    Camera->SetPlanView(false,Roof,View,Start,Size);F.Settle();
    const auto After=Camera->CaptureReplayPose();
    TestFalse(TEXT("Perspective resumes"),Camera->IsPlanView());
    TestTrue(TEXT("Exact previous perspective pose restored"),After.Pivot.Equals(Before.Pivot,.01)&&
        After.Rotation.Equals(Before.Rotation,.01)&&After.SocketOffset.Equals(Before.SocketOffset,.01)&&
        FMath::IsNearlyEqual(After.Distance,Before.Distance,.01f)&&After.ObjectPivot==Before.ObjectPivot);
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSCameraPlanShadows,
    "GHS.WarehouseCamera.Plan.ShadowsFollowOnlyTheWarehousePlan", GHSCameraFocusTests::Flags)
bool FGHSCameraPlanShadows::RunTest(const FString&)
{
    GHSCameraFocusTests::FFixture F;
    if (!TestNotNull(TEXT("Camera"), F.Camera)) return false;
    const FSceneViewExtensionContext Context(F.World->Scene);
    const auto OtherExtensions = GEngine->ViewExtensions->GatherActiveExtensions(Context);
    auto DrawFlags = [&](const AActor* Target, bool bSceneCapture, double Offset = 0.)
    {
        FEngineShowFlags Flags(ESFIM_Game);
        Flags.SetDynamicShadows(true);
        Flags.SetAmbientOcclusion(true);
        FSceneViewFamilyContext Family(FSceneViewFamily::ConstructionValues(nullptr, F.World->Scene, Flags));
        FMinimalViewInfo CameraView;
        F.Camera->CalcCamera(0.f, CameraView);
        FSceneViewInitOptions Options;
        Options.ViewFamily = &Family;
        Options.ViewActor = Target;
        Options.bIsSceneCapture = bSceneCapture;
        Options.SetViewRectangle(FIntRect(0, 0, 1600, 900));
        Options.ViewOrigin = FVector(Offset, 0., 0.);
        Options.ViewRotationMatrix = FMatrix::Identity;
        Options.ProjectionMatrix = CameraView.CalculateProjectionMatrix();
        FSceneView View(Options);
        View.AntiAliasingMethod = AAM_TSR;
        View.PrimaryScreenPercentageMethod = EPrimaryScreenPercentageMethod::TemporalUpscale;
        for (const auto& Extension : GEngine->ViewExtensions->GatherActiveExtensions(Context))
            if (!OtherExtensions.Contains(Extension)) Extension->SetupView(Family, View);
        const bool bStillPlan = Target == F.Camera && !bSceneCapture && F.Camera->IsPlanView() && Offset == 0.;
        TestEqual(TEXT("Temporal filtering is replaced only in the stationary plan"), View.AntiAliasingMethod,
            bStillPlan ? AAM_FXAA : AAM_TSR);
        TestEqual(TEXT("Upscaling follows the active sampling method"), View.PrimaryScreenPercentageMethod,
            bStillPlan ? EPrimaryScreenPercentageMethod::SpatialUpscale : EPrimaryScreenPercentageMethod::TemporalUpscale);
        TestEqual(TEXT("A stationary plan has a fixed pixel grid"), View.bAllowTemporalJitter, !bStillPlan);
        return Family.EngineShowFlags;
    };
    F.Camera->SetPlanView(true, FBox(FVector(-5000), FVector(5000)), {1600,900}, {0,0}, {1100,900});
    const auto PlanFlags = DrawFlags(F.Camera, false);
    TestFalse(TEXT("Plan disables cast shadows"), bool(PlanFlags.DynamicShadows));
    TestFalse(TEXT("Plan disables ambient occlusion"), bool(PlanFlags.AmbientOcclusion));
    TestTrue(TEXT("A different view target keeps its shadows"), bool(DrawFlags(nullptr, false).DynamicShadows));
    TestTrue(TEXT("Scene captures keep their shadows"), bool(DrawFlags(F.Camera, true).DynamicShadows));
    DrawFlags(F.Camera, false, 80.);
    F.Camera->EndPlanView();
    const auto PerspectiveFlags = DrawFlags(F.Camera, false);
    TestTrue(TEXT("Perspective keeps its shadows and occlusion"), PerspectiveFlags.DynamicShadows && PerspectiveFlags.AmbientOcclusion);
    return true;
}
#endif
