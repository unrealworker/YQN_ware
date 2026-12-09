#if WITH_DEV_AUTOMATION_TESTS
#include "../MPRRackInventory.h"
#include "../WarehouseLocationSnapshot.h"
#include "GHSAutomationTestFlags.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonSerializer.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMPRRackSlotOccupancy, "MPR.Inventory.RackSlotOccupancy",
    GHSAutomationTests::ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FMPRRackSlotOccupancy::RunTest(const FString&)
{
    UWorld* World=UWorld::CreateWorld(EWorldType::Game,false);
    if (!World || !GEngine) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    ON_SCOPE_EXIT { GEngine->DestroyWorldContext(World); World->DestroyWorld(false); };
    World->InitializeActorsForPlay(FURL());

    // One known CAD frame and two neighboring physical slots in the 66 mapping.
    const FTransform Pose(FRotator(0,-90,0),FVector(1929.316,-5502.569,0));
    auto* Owner=World->SpawnActor<AActor>();
    auto* Support=NewObject<UInstancedStaticMeshComponent>(Owner);
    auto* Frame=LoadObject<UStaticMesh>(nullptr,TEXT("/Game/MPRWarehouse/InteriorCAD20261112/Meshes/SM_MPR_CADRack_F7_W144_Standard.SM_MPR_CADRack_F7_W144_Standard"));
    if (!TestNotNull(TEXT("Mapped frame asset is available"),Frame)) return false;
    Support->SetStaticMesh(Frame);
    Owner->AddInstanceComponent(Support);
    Support->RegisterComponent();
    Support->AddInstance(Pose,true);
    FMPRRackInventory Inventory;

    auto CargoCount=[&]
    {
        int32 Count=0;
        TInlineComponentArray<UInstancedStaticMeshComponent*> Components(Owner);
        for (const auto* C : Components)
            if (C->ComponentHasTag(TEXT("MPRInventoryRackCargo"))) Count+=C->GetInstanceCount();
        return Count;
    };
    auto ApplyRows=[&](const FString& Rows,TFunction<void()> AfterQueue={})
    {
        const FString Json=TEXT("{\"warehouse_id\":\"66\",\"source_read_at_utc\":\"2026-12-06T12:00:00Z\",\"locations\":[")+Rows+TEXT("],\"next_after_location_id\":null}");
        FTCHARToUTF8 Utf8(*Json);
        auto Read=WarehouseLocationSnapshot::Parse(MakeArrayView(reinterpret_cast<const uint8*>(Utf8.Get()),Utf8.Length()),TEXT("66"));
        if (!Read.Snapshot) return false;
        TOptional<bool> Completed;
        Inventory.Queue(Read.Snapshot,[&](bool Success) { Completed=Success; });
        if (AfterQueue) AfterQueue();
        const double Deadline=FPlatformTime::Seconds()+5;
        while (!Completed.IsSet() && FPlatformTime::Seconds()<Deadline)
        {
            Inventory.Tick(World);
            if (IsAsyncLoading()) FlushAsyncLoading();
            if (!Completed.IsSet()) FPlatformProcess::SleepNoStats(.001f);
        }
        return Completed.Get(false);
    };
    auto Apply=[&](int32 FirstQuantity, int32 SecondQuantity)
    {
        return ApplyRows(FString::Printf(TEXT("{\"location_id\":\"149792\",\"location_code\":\"MPR-R38-01-01\",\"warehouse_area_id\":\"425\",\"inventory\":{\"quantity\":%d,\"inventory_record_count\":1}},")
            TEXT("{\"location_id\":\"149797\",\"location_code\":\"MPR-R38-02-01\",\"warehouse_area_id\":\"425\",\"inventory\":{\"quantity\":%d,\"inventory_record_count\":1}}"),FirstQuantity,SecondQuantity));
    };
    auto PickFirst=[&] { return Inventory.Pick(Pose.TransformPosition(FVector(116.84,-400,35.56)),Pose.TransformVector(FVector::YAxisVector)); };

    TestEqual(TEXT("Frame starts empty"),CargoCount(),0);
    if (!TestTrue(TEXT("Map the complete snapshot"),Apply(42,0))) return false;
    TestEqual(TEXT("Both WMS identities mapped"),Inventory.GetMapped(),2);
    TestEqual(TEXT("Only one occupied slot"),Inventory.GetOccupied(),1);
    TestEqual(TEXT("One visible load"),CargoCount(),1);
    FMPRInventoryHit RackHit;
    TestTrue(TEXT("Shared ray hit includes live bounds"),Inventory.PickRay(Pose.TransformPosition(FVector(116.84,-400,35.56)),Pose.TransformVector(FVector::YAxisVector),RackHit));
    FBox Current(ForceInit);
    TestTrue(TEXT("Focus and overlay resolve the selected cargo world box"),Inventory.Resolve(RackHit,Current) && Current.Equals(RackHit.Bounds,.01));
    auto Hit=PickFirst();
    if (!TestTrue(TEXT("Rotated rack cargo is selectable"),Hit.IsValid())) return false;
    TestEqual(TEXT("Selection uses correct WMS location ID"),Hit->GetObjectField(TEXT("inventory"))->GetStringField(TEXT("locationId")),FString(TEXT("149792")));
    Inventory.SetVisible(false);
    TestFalse(TEXT("Hidden material no longer supplies overlay bounds"),Inventory.Resolve(RackHit,Current));
    TestFalse(TEXT("Hidden cargo cannot be selected"),PickFirst().IsValid());
    Inventory.SetVisible(true);
    if (!TestTrue(TEXT("Refresh moves stock to other slot"),Apply(0,5))) return false;
    TestEqual(TEXT("Refresh leaves one instance"),CargoCount(),1);
    TestFalse(TEXT("Cleared slot no longer selectable"),PickFirst().IsValid());
    TestTrue(TEXT("Cleared slot resolves to the same pallet base bounds as GHS"),Inventory.Resolve(RackHit,Current) && Current.GetSize().Z<=17.01);
    if (!TestTrue(TEXT("All-empty refresh succeeds"),Apply(0,0))) return false;
    TestEqual(TEXT("Refresh removes last cargo"),CargoCount(),0);

    const FString LowAndTall=TEXT("{\"location_id\":\"149793\",\"location_code\":\"MPR-R38-01-02\",\"warehouse_area_id\":\"425\",\"inventory\":{\"quantity\":12,\"inventory_record_count\":1}},")
        TEXT("{\"location_id\":\"149795\",\"location_code\":\"MPR-R38-01-04\",\"warehouse_area_id\":\"425\",\"inventory\":{\"quantity\":7,\"inventory_record_count\":1}}");
    if (!TestTrue(TEXT("A multilevel rack can hold low and tall loads together"),ApplyRows(LowAndTall))) return false;
    TestEqual(TEXT("Each occupied position has one load"),CargoCount(),2);
    TSet<FName> PalletMeshes;
    TInlineComponentArray<UInstancedStaticMeshComponent*> PalletComponents(Owner);
    for (auto* Component : PalletComponents)
    {
        if (!Component->ComponentHasTag(TEXT("MPRInventoryRackCargo")) || !Component->GetInstanceCount()) continue;
        FTransform Instance;
        if (!Component->GetInstanceTransform(0,Instance,true)) return false;
        TestTrue(TEXT("Each measured pallet is placed at native scale"),Instance.GetScale3D().Equals(FVector::OneVector,.001));
        PalletMeshes.Add(Component->GetStaticMesh()->GetFName());
    }
    TestTrue(TEXT("Each height uses its own original mesh"),PalletMeshes.Contains(TEXT("SM_MPR_RackLoad_H553800")) &&
        PalletMeshes.Contains(TEXT("SM_MPR_RackLoad_H1930400")));
    auto UpperHit=Inventory.Pick(Pose.TransformPosition(FVector(116.84,-400,316.3201)),Pose.TransformVector(FVector::YAxisVector));
    if (!TestTrue(TEXT("Upper load is selectable on mixed rack"),UpperHit.IsValid())) return false;
    TestEqual(TEXT("The selected load is still bound to its WMS slot"),UpperHit->GetStringField(TEXT("locationCode")),FString(TEXT("MPR-R38-01-04")));
    auto AwaitCargoCount=[&](int32 Expected)
    {
        const double Deadline=FPlatformTime::Seconds()+5;
        do { Inventory.Tick(World); } while (CargoCount()!=Expected && FPlatformTime::Seconds()<Deadline);
        return CargoCount()==Expected;
    };
    FMPRInventoryHit LowHit;
    TestTrue(TEXT("Lower occupied stock can be picked before plan projection"),
        Inventory.PickRay(Pose.TransformPosition(FVector(116.84,-400,111.5099)),Pose.TransformVector(FVector::YAxisVector),LowHit));
    Inventory.SetPlanView(true);
    TestTrue(TEXT("Plan shows one load for the two occupied levels"),AwaitCargoCount(1));
    auto PlanPick=Inventory.Pick(Pose.TransformPosition(FVector(116.84,0,2000)), -FVector::UpVector);
    if (!TestTrue(TEXT("Projected top load can be picked"),PlanPick.IsValid())) return false;
    TestEqual(TEXT("Projected load retains its real fourth-level WMS identity"),
        PlanPick->GetStringField(TEXT("locationCode")),FString(TEXT("MPR-R38-01-04")));
    TestFalse(TEXT("The lower selection cannot focus hidden material"),Inventory.Resolve(LowHit,Current));
    Inventory.SetPlanView(false);
    TestTrue(TEXT("Returning to perspective restores both heights"),AwaitCargoCount(2));
    if (!TestTrue(TEXT("Clear mixed rack"),Apply(0,0))) return false;
    TestEqual(TEXT("All height groups were emptied"),CargoCount(),0);

    FString Text;
    TSharedPtr<FJsonObject> Bins;
    if (!FFileHelper::LoadFileToString(Text,*(FPaths::ProjectContentDir()/TEXT("GHSTwinUI/data/mpr-bin-inventory.json"))) ||
        !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Bins)) return false;
    TSharedPtr<FJsonObject> BinRack;
    for (const auto& Entry : Bins->GetArrayField(TEXT("racks")))
    {
        auto Candidate=Entry->AsObject();
        int32 Digits=2;
        Candidate->TryGetNumberField(TEXT("positionDigits"),Digits);
        if (Digits==2 && Candidate->GetNumberField(TEXT("first"))<90)
        {
            BinRack=Candidate;
            break;
        }
    }
    if (!TestTrue(TEXT("A rack with two-digit positions is available"),BinRack.IsValid())) return false;
    const auto& Location=BinRack->GetArrayField(TEXT("position"));
    const FTransform BinPose(FRotator(0,BinRack->GetNumberField(TEXT("yaw")),0),
        FVector(Location[0]->AsNumber(),Location[1]->AsNumber(),Location[2]->AsNumber()));
    const FString Name=BinRack->GetStringField(TEXT("mesh"));
    auto* BinFrame=LoadObject<UStaticMesh>(nullptr,*(TEXT("/Game/MPRWarehouse/InteriorCAD20261112/Meshes/")+Name+TEXT(".")+Name));
    if (!TestNotNull(TEXT("20-level frame asset is available"),BinFrame)) return false;
    auto* BinSupport=NewObject<UInstancedStaticMeshComponent>(Owner);
    BinSupport->SetStaticMesh(BinFrame);
    Owner->AddInstanceComponent(BinSupport);
    BinSupport->RegisterComponent();
    BinSupport->AddInstance(BinPose,true);
    const auto& Sides=BinRack->GetArrayField(TEXT("rows"));
    const int32 First=int32(BinRack->GetNumberField(TEXT("first")));
    const FString LeftCode=FString::Printf(TEXT("MPR-%s-%02d-01"),*Sides[0]->AsString(),First);
    const FString RightCode=FString::Printf(TEXT("MPR-%s-%02d-20"),*Sides[1]->AsString(),First+8);
    const FString Area=BinRack->GetStringField(TEXT("area"));
    auto Row=[&](const TCHAR* Id,const FString& Code) { return FString::Printf(
        TEXT("{\"location_id\":\"%s\",\"location_code\":\"%s\",\"warehouse_area_id\":\"%s\",\"inventory\":{\"quantity\":3,\"inventory_record_count\":1}}"),Id,*Code,*Area); };
    if (!TestTrue(TEXT("Both small bins map"),ApplyRows(Row(TEXT("900001"),LeftCode)+TEXT(",")+Row(TEXT("900002"),RightCode)))) return false;
    TestEqual(TEXT("Only two bins occupied"),CargoCount(),2);
    TInlineComponentArray<UInstancedStaticMeshComponent*> CargoComponents(Owner);
    const auto MatchedCargo = CargoComponents.FindByPredicate([&](const auto* Component) {
        return Component->ComponentHasTag(TEXT("MPRInventoryRackCargo")) && Component->GetAttachParent()==BinSupport;
    });
    if (!TestNotNull(TEXT("Small carton component on this rack"),MatchedCargo)) return false;
    UStaticMesh* CartonMesh=(*MatchedCargo)->GetStaticMesh();
    if (!TestNotNull(TEXT("Small carton mesh exists"),CartonMesh)) return false;
    TestEqual(TEXT("Uses the original F20 carton geometry"),CartonMesh->GetFName(),FName(TEXT("SM_MPR_F20_Carton")));
    TestFalse(TEXT("F20 cartons do not cast shadows"),bool((*MatchedCargo)->CastShadow));
    TestEqual(TEXT("Body, packing tape and label keep their materials"),CartonMesh->GetStaticMaterials().Num(),3);
    for (int32 Index=0;Index<2;++Index)
    {
        FTransform WorldPose;
        if (!(*MatchedCargo)->GetInstanceTransform(Index,WorldPose,true)) return false;
        const FTransform Local=WorldPose.GetRelativeTransform(BinPose);
        const FVector LabelNormal=Local.TransformVectorNoScale(-FVector::YAxisVector);
        TestTrue(TEXT("Label faces its own aisle"),LabelNormal.Y*Local.GetLocation().Y>0.);
        TestTrue(TEXT("Carton keeps its CAD dimensions"),Local.GetScale3D().Equals(FVector::OneVector,.001));
    }
    const auto& Heights=Bins->GetArrayField(TEXT("levels"));
    auto PickBin=[&](int Side,int Level,double X,const FString& Code)
    {
        const FVector Start=BinPose.TransformPosition(FVector(X,Side*200.,Heights[Level-1]->AsNumber()));
        const auto Selected=Inventory.Pick(Start,BinPose.TransformVector(FVector(0,-Side,0)));
        return Selected && Selected->GetNumberField(TEXT("level"))==Level &&
            Selected->GetObjectField(TEXT("inventory"))->GetStringField(TEXT("locationCode"))==Code;
    };
    TestTrue(TEXT("First column on low-X aisle side is level 1"),PickBin(-1,1,4*40.64,LeftCode));
    TestTrue(TEXT("Opposite side and last column resolve level 20"),PickBin(1,20,-4*40.64,RightCode));

    // CAD 2CE6D2, 1130 layout: M33 and M34 share a rack, with three-digit WMS positions.
    const FTransform M33Pose(FRotator(0,-90,0),FVector(-8084.925,-5502.569,0));
    BinSupport->AddInstance(M33Pose,true);
    const FString M34Code=TEXT("MPR-M34-001-01");
    const FString ThirdDigitRows=TEXT("{\"location_id\":\"2871561\",\"location_code\":\"MPR-M33-001-01\",\"warehouse_area_id\":\"182\",\"inventory\":{\"quantity\":0,\"inventory_record_count\":1}},")
        TEXT("{\"location_id\":\"2877501\",\"location_code\":\"MPR-M34-001-01\",\"warehouse_area_id\":\"182\",\"inventory\":{\"quantity\":1,\"inventory_record_count\":1}},")
        TEXT("{\"location_id\":\"900003\",\"location_code\":\"MPR-M33-01-01\",\"warehouse_area_id\":\"182\",\"inventory\":{\"quantity\":3,\"inventory_record_count\":1}}");
    if (!TestTrue(TEXT("Three-digit warehouse positions map"),ApplyRows(ThirdDigitRows))) return false;
    TestEqual(TEXT("Only exact M33 and M34 codes match"),Inventory.GetMapped(),2);
    TestEqual(TEXT("Only occupied M34 side renders"),CargoCount(),1);
    const FVector M34Ray=M33Pose.TransformPosition(FVector(4*40.64,200,Heights[0]->AsNumber()));
    auto M34Hit=Inventory.Pick(M34Ray,M33Pose.TransformVector(-FVector::YAxisVector));
    if (!TestTrue(TEXT("Three-digit location is selectable"),M34Hit.IsValid())) return false;
    const auto M34Stock=M34Hit->GetObjectField(TEXT("inventory"));
    TestEqual(TEXT("Three-digit location keeps its leading zeroes"),M34Stock->GetStringField(TEXT("locationCode")),M34Code);
    TestEqual(TEXT("M34 first bin matches its WMS identity"),M34Stock->GetStringField(TEXT("locationId")),FString(TEXT("2877501")));

    // CAD 2CE6BC holds WMS area 380 on a subset of its M33 slots and 182 on M34.
    BinSupport->AddInstance(FTransform(FRotator(0,-90,0),FVector(-8084.925,-4755.809,0)),true);
    const FString MixedAreaRows=TEXT("{\"location_id\":\"2871921\",\"location_code\":\"MPR-M33-019-01\",\"warehouse_area_id\":\"380\",\"inventory\":{\"quantity\":0,\"inventory_record_count\":1}},")
        TEXT("{\"location_id\":\"2877861\",\"location_code\":\"MPR-M34-019-01\",\"warehouse_area_id\":\"182\",\"inventory\":{\"quantity\":4,\"inventory_record_count\":1}},")
        TEXT("{\"location_id\":\"2871923\",\"location_code\":\"MPR-M33-019-03\",\"warehouse_area_id\":\"182\",\"inventory\":{\"quantity\":4,\"inventory_record_count\":1}}");
    if (!TestTrue(TEXT("Both areas can share a physical frame"),ApplyRows(MixedAreaRows))) return false;
    TestEqual(TEXT("Each slot requires its own warehouse area"),Inventory.GetMapped(),2);
    TestEqual(TEXT("Wrong-area stock stays hidden"),CargoCount(),1);

    if (!TestTrue(TEXT("Empty snapshot clears all cargo"),ApplyRows(TEXT("")))) return false;
    const FString Prefix=LeftCode.LeftChop(2);
    FString FourLayers;
    for (int32 Level=1;Level<=4;++Level)
    {
        if (Level>1) FourLayers+=TEXT(",");
        FourLayers+=Row(*FString::FromInt(920000+Level),Prefix+FString::Printf(TEXT("%02d"),Level));
    }
    if (!TestTrue(TEXT("Snapshot adds four layers on a single small-bin rack"),ApplyRows(FourLayers))) return false;
    TestEqual(TEXT("All occupied levels visible in perspective"),CargoCount(),4);
    UInstancedStaticMeshComponent* Cartons=*MatchedCargo;
    Cartons->SetNumCustomDataFloats(1);
    TestTrue(TEXT("Mark a displayed instance before refresh"),Cartons->SetCustomDataValue(0,0,.625f,false));
    if (!TestTrue(TEXT("Apply unchanged snapshot"),ApplyRows(FourLayers))) return false;
    TestTrue(TEXT("Unchanged occupancy retains its instances"),
        Cartons->PerInstanceSMCustomData.IsValidIndex(0) && Cartons->PerInstanceSMCustomData[0]==.625f);
    if (!TestTrue(TEXT("Clear the single rack"),ApplyRows(TEXT("")))) return false;
    TestEqual(TEXT("Clearing occupied slots removes their cargo"),CargoCount(),0);

    if (!TestTrue(TEXT("Switch to plan with a pending sync"),ApplyRows(FourLayers,[&]
        { Inventory.SetPlanView(true); }))) return false;
    TestEqual(TEXT("Pending snapshot applies to the selected view"),CargoCount(),1);
    if (!TestTrue(TEXT("Clear plan before testing its first visible stock"),ApplyRows(TEXT("")))) return false;
    Inventory.SetPlanView(true);
    if (!TestTrue(TEXT("Synchronize directly into plan view"),ApplyRows(FourLayers))) return false;
    TestEqual(TEXT("Four occupied layers become one carton"),CargoCount(),1);
    FMPRInventoryHit Projected;
    TestTrue(TEXT("Plan ray hits the projected fourth-layer carton"),
        Inventory.PickRay(BinPose.TransformPosition(FVector(4*40.64,-26.67,1500)),-FVector::UpVector,Projected));
    TestEqual(TEXT("Top visible cargo keeps true WMS ID"),Projected.LocationId,FString(TEXT("920004")));
    TestTrue(TEXT("Carton moves onto top shelf"),FMath::IsNearlyEqual(Projected.Bounds.GetCenter().Z,Heights.Last()->AsNumber(),.01));
    if (!TestTrue(TEXT("Empty plan is selectable as empty with no cargo"),ApplyRows(ThirdDigitRows))) return false;
    TestEqual(TEXT("Only the occupied M34 column renders in plan"),CargoCount(),1);
    FMPRInventoryHit EmptyColumn;
    TestTrue(TEXT("Empty column retains its own WMS selection"),
        Inventory.PickRay(M33Pose.TransformPosition(FVector(4*40.64,-26.67,1500)),-FVector::UpVector,EmptyColumn) &&
        EmptyColumn.LocationId==TEXT("2871561"));
    return true;
}
#endif
