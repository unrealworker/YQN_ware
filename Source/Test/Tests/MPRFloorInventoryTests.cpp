#if WITH_DEV_AUTOMATION_TESTS
#include "../MPRFloorInventory.h"
#include "../WarehouseLocationSnapshot.h"
#include "GHSAutomationTestFlags.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/Level.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FMPRFloorZoneOccupancy, "MPR.Inventory.FloorZoneOccupancy",
    GHSAutomationTests::ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FMPRFloorZoneOccupancy::RunTest(const FString&)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!World || !GEngine) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    World->InitializeActorsForPlay(FURL());
    FMPRFloorInventory Inventory;
    Inventory.Tick(World);
    // The entry map exists first. Only the streamed destination has warehouse pallets.
    ULevel* Destination = NewObject<ULevel>(World, NAME_None, RF_Transient);
    Destination->OwningWorld = World;
    World->AddLevel(Destination);
    FActorSpawnParameters Spawn;
    Spawn.OverrideLevel = Destination;
    AActor* Owner = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Spawn);
    TestTrue(TEXT("Pallets belong to the streamed destination"), Owner && Owner->GetLevel() == Destination);
    auto* Floor = NewObject<UHierarchicalInstancedStaticMeshComponent>(Owner);
    Floor->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
    Floor->ComponentTags.Add(TEXT("MPRInventoryFloor"));
    Floor->SetNumCustomDataFloats(5);
    Owner->AddInstanceComponent(Floor);
    Floor->RegisterComponent();
    for (auto Center : {FVector(-17918.684,370.075,0), FVector(-18050.764,370.075,0), FVector(0,0,0)})
        Floor->AddInstance(FTransform(Center));

    int32 Mapped = INDEX_NONE;
    auto Submit = [&](const FString& Rows)
    {
        const FString Json = TEXT("{\"warehouse_id\":\"66\",\"source_read_at_utc\":\"2026-12-04T11:00:00Z\",\"locations\":[") +
            Rows + TEXT("],\"next_after_location_id\":null}");
        FTCHARToUTF8 Utf8(*Json);
        auto Read = WarehouseLocationSnapshot::Parse(MakeArrayView(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length()), TEXT("66"));
        if (!Read.Snapshot || !Inventory.Queue(*Read.Snapshot, [&](int32 Count) { Mapped = Count; })) return false;
        for (int32 Frame = 0; Frame < 60; ++Frame) Inventory.Tick(World);
        return true;
    };
    auto Visible = [&](int32 Index) { return Floor->PerInstanceSMCustomData[Index*5+1] == 1.f; };
    const FString Full = TEXT("{\"location_id\":\"781723\",\"location_code\":\"M-A-20\",\"warehouse_area_id\":\"221\",")
        TEXT("\"inventory\":{\"quantity\":23,\"inventory_record_count\":1}}");
    TestFalse(TEXT("No initial cargo"), Visible(0) || Visible(1) || Visible(2));
    TestTrue(TEXT("Verified occupied zone updates both physical pallets only"),
        Submit(Full) && Mapped == 1 && Visible(0) && Visible(1) && !Visible(2));
    const FVector FloorRay(-17918.684,370.075,500);
    FMPRInventoryHit FloorHit;
    TestTrue(TEXT("Floor returns an occupied pallet's real bounds"),Inventory.PickRay(FloorRay,-FVector::ZAxisVector,FloorHit) &&
        FloorHit.bFloor && FloorHit.LocationId==TEXT("781723") && FloorHit.SlotIndex==0 && FloorHit.Bounds.GetSize().Z>17.);
    FBox Current(ForceInit);
    TestTrue(TEXT("Selected floor pallet is resolvable"),Inventory.Resolve(FloorHit,Current) && Current.Equals(FloorHit.Bounds,.01));
    FMPRInventoryHit Nearer;
    Nearer.Distance=1;
    TestFalse(TEXT("Further floor cannot mask a closer rack"),Inventory.PickRay(FloorRay,-FVector::ZAxisVector,Nearer));
    Inventory.SetVisible(false);
    TestFalse(TEXT("Layer hide drops floor selection bounds"),Inventory.Resolve(FloorHit,Current));
    Inventory.SetVisible(true);
    TestFalse(TEXT("Conflicting zone identity refuses the refresh"), Submit(Full.Replace(TEXT("221"), TEXT("220"))));
    TestTrue(TEXT("Failed refresh retains current cargo"), Visible(0) && Visible(1));
    TestTrue(TEXT("Successful empty zone clears both physical pallets"),
        Submit(Full.Replace(TEXT("23,"), TEXT("0,"))) && Mapped == 1 && !Visible(0) && !Visible(1));
    TestTrue(TEXT("Only empty pallet base stays selectable"),Inventory.Resolve(FloorHit,Current) && Current.GetSize().Z<=17.01);
    TestTrue(TEXT("Disappearing zone clears previous contents"),
        Submit(Full) && Submit(TEXT("")) && Mapped == 0 && !Visible(0) && !Visible(1));
    TestFalse(TEXT("Removed WMS row drops selected pallet"),Inventory.Resolve(FloorHit,Current));
    GEngine->DestroyWorldContext(World);
    World->DestroyWorld(false);
    return true;
}
#endif
