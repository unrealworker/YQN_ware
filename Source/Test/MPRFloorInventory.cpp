#include "MPRFloorInventory.h"
#include "GHSTwinSceneData.h"
#include "WarehouseLocationSnapshot.h"
#include "WarehouseInventoryFrameSlice.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/Level.h"
#include "Engine/LevelStreaming.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"

namespace
{
// 1120 DXF ZONE_CODE on FL_PALLET_48W_40D_STD. Each zone has two uniquely
// matched CAD pallet centers, at the same world Y and at these two world Xs (cm).
constexpr double PalletX[] = {-17918.684, -18050.764};
struct FBinding { const TCHAR* Code; const TCHAR* WmsId; double Y; };
constexpr FBinding Bindings[] = {
    {TEXT("M-A-20"), TEXT("781723"), 370.075},
    {TEXT("M-A-21"), TEXT("781724"), 471.675},
    {TEXT("M-A-22"), TEXT("781725"), 573.275},
    {TEXT("M-A-23"), TEXT("781726"), 933.284},
    {TEXT("M-A-24"), TEXT("781727"), 1060.284},
    {TEXT("M-A-25"), TEXT("781728"), 1187.284},
    {TEXT("M-A-26"), TEXT("781729"), 1314.284},
    {TEXT("M-A-27"), TEXT("781730"), 1441.284},
    {TEXT("M-A-28"), TEXT("781731"), 1568.284},
    {TEXT("M-A-29"), TEXT("781732"), 1695.284},
    {TEXT("M-A-30"), TEXT("781733"), 1822.284},
    {TEXT("M-A-31"), TEXT("781734"), 1949.284},
    {TEXT("M-A-32"), TEXT("781735"), 2228.684},
    {TEXT("M-A-33"), TEXT("781736"), 2355.684},
    {TEXT("M-A-34"), TEXT("781737"), 2489.462},
    {TEXT("M-A-35"), TEXT("781738"), 2616.462},
    {TEXT("M-A-36"), TEXT("781739"), 2743.462},
    {TEXT("M-A-37"), TEXT("781740"), 2870.462},
    {TEXT("M-A-38"), TEXT("781741"), 2997.462},
    {TEXT("M-A-39"), TEXT("781742"), 3124.462},
    {TEXT("M-A-40"), TEXT("781743"), 3251.462},
    {TEXT("M-A-41"), TEXT("781744"), 3378.462},
    {TEXT("M-A-42"), TEXT("781745"), 3505.462},
    {TEXT("M-A-43"), TEXT("781746"), 3632.462},
    {TEXT("M-A-44"), TEXT("781747"), 3759.462},
    {TEXT("M-A-45"), TEXT("781748"), 3886.462},
    {TEXT("M-A-46"), TEXT("781749"), 4013.462},
    {TEXT("M-A-47"), TEXT("781750"), 4140.462},
    {TEXT("M-A-48"), TEXT("781751"), 4267.462},
    {TEXT("M-A-49"), TEXT("781752"), 4394.462},
    {TEXT("M-A-50"), TEXT("781753"), 4521.462},
    {TEXT("M-A-51"), TEXT("781754"), 4648.462},
    {TEXT("M-A-52"), TEXT("781755"), 4775.462},
    {TEXT("M-A-53"), TEXT("781756"), 4902.462},
    {TEXT("M-A-54"), TEXT("781757"), 5029.462},
    {TEXT("M-A-55"), TEXT("781758"), 5156.462},
    {TEXT("M-A-56"), TEXT("781759"), 5283.462},
    {TEXT("M-A-57"), TEXT("781760"), 5410.462},
    {TEXT("M-A-58"), TEXT("781761"), 5537.462},
    {TEXT("M-A-59"), TEXT("781762"), 5664.462},
    {TEXT("M-A-60"), TEXT("781763"), 5791.462},
    {TEXT("M-A-61"), TEXT("781764"), 5918.462},
    {TEXT("M-A-62"), TEXT("781765"), 6045.462},
    {TEXT("M-A-63"), TEXT("781766"), 6172.462},
};
const FName FloorTag(TEXT("MPRInventoryFloor"));

bool MatchesCenter(UHierarchicalInstancedStaticMeshComponent* Component, int32 Index, const FVector& Center)
{
    FTransform Pose;
    return Component && Component->NumCustomDataFloats == 5 &&
        Component->GetInstanceTransform(Index, Pose, true) && Pose.GetLocation().Equals(Center, 0.1);
}
}

void FMPRFloorInventory::Bind(UHierarchicalInstancedStaticMeshComponent* Component)
{
    if (!Component->ComponentHasTag(FloorTag) || Component->NumCustomDataFloats != 5) return;
    FloorComponents.AddUnique(Component);
    if (!bVisible) Component->SetVisibility(false);
    for (int32 Index = 0; Index < Component->GetInstanceCount(); ++Index)
    {
        FTransform Pose;
        if (!Component->GetInstanceTransform(Index, Pose, true)) continue;
        for (int32 Zone = 0; Zone < ZoneCount; ++Zone)
        {
            for (int32 Side = 0; Side < 2; ++Side)
            {
                if (!Pose.GetLocation().Equals(FVector(PalletX[Side], Bindings[Zone].Y, 0), 0.1)) continue;
                FPallet& Target = Zones[Zone].Pallets[Side];
                Target.Ambiguous |= Target.Instance != INDEX_NONE;
                Target.Component = Component;
                Target.Instance = Index;
            }
        }
    }
}

bool FMPRFloorInventory::Queue(const FWarehouseLocationSnapshot& Snapshot, TFunction<void(int32)> OnApplied)
{
    static_assert(UE_ARRAY_COUNT(Bindings) == ZoneCount);
    FDateTime ReadAt;
    if (Completion || !OnApplied || Snapshot.WarehouseId != TEXT("66") ||
        !FDateTime::ParseIso8601(*Snapshot.SourceReadAtUtc, ReadAt) || ReadAt < LastRead) return false;
    // Stage all identity checks before changing any scene inventory.
    for (int32 Zone = 0; Zone < ZoneCount; ++Zone)
    {
        const FBinding& Binding = Bindings[Zone];
        const auto* Stock = Snapshot.FindById(Binding.WmsId);
        if (Stock != Snapshot.FindByCode(Binding.Code) || (Stock &&
            (!Stock->Code.Equals(Binding.Code, ESearchCase::CaseSensitive) || Stock->AreaId != TEXT("221")))) return false;
        Zones[Zone].HasStockRow = Stock != nullptr;
        Zones[Zone].Occupied = Stock && Stock->State == EGHSInventoryState::Occupied;
    }
    LastRead = ReadAt;
    for (auto& Zone : Zones)
        for (auto& Pallet : Zone.Pallets) Pallet = {};
    NextLevel = NextActor = 0;
    Indexed = false;
    MappedZones = UpdatedPallets = NextZone = ZoneSlice = 0;
    Completion = MoveTemp(OnApplied);
    return true;
}

void FMPRFloorInventory::Tick(UWorld* World)
{
    if (!Completion || !World) return;
    if (!Indexed)
    {
        // The portal preloads the destination hidden in the globe world.
        static const FName MprMap(TEXT("/Game/Maps/MPR_CAD_Warehouse_B50B57"));
        for (const auto* Stream : World->GetStreamingLevels())
            if (Stream && Stream->PackageNameToLoad == MprMap && !Stream->IsLevelVisible()) return;
        const auto& Levels = World->GetLevels();
        int32 Budget = 24;
        while (NextLevel < Levels.Num() && Budget > 0)
        {
            const auto* Level = Levels[NextLevel];
            if (!Level || NextActor >= Level->Actors.Num())
            {
                ++NextLevel;
                NextActor = 0;
                continue;
            }
            --Budget;
            if (AActor* Actor = Level->Actors[NextActor++]; IsValid(Actor))
            {
                TInlineComponentArray<UHierarchicalInstancedStaticMeshComponent*> Components(Actor);
                for (auto* Component : Components) Bind(Component);
            }
        }
        Indexed = NextLevel >= Levels.Num();
        return;
    }
    while (NextZone < ZoneCount)
    {
        const FZone& Zone = Zones[NextZone];
        bool ValidPair = true;
        for (int32 Side = 0; Side < 2; ++Side)
        {
            const FPallet& Target = Zone.Pallets[Side];
            if (Target.Ambiguous || !MatchesCenter(Target.Component.Get(), Target.Instance, FVector(PalletX[Side], Bindings[NextZone].Y, 0)))
                ValidPair = false;
        }
        if (!ValidPair)
        {
            DisplayZones[NextZone++]={};
            ZoneSlice=0;
            continue;
        }
        const float Value = Zone.Occupied ? 1.f : 0.f;
        using namespace WarehouseInventoryFrameSlice;
        const int32 PalletCount=UE_ARRAY_COUNT(Zone.Pallets);
        const int32 End=Boundary(PalletCount,ZoneSlice+1);
        for (int32 Side=Boundary(PalletCount,ZoneSlice);Side<End;++Side)
        {
            const FPallet& Target=Zone.Pallets[Side];
            auto* Component = Target.Component.Get();
            const int32 Offset = Target.Instance * Component->NumCustomDataFloats + 1;
            if (Component->PerInstanceSMCustomData.IsValidIndex(Offset) &&
                Component->PerInstanceSMCustomData[Offset] != Value && Component->SetCustomDataValue(Target.Instance, 1, Value, false))
                ++UpdatedPallets;
        }
        if (++ZoneSlice==FramesPerRack)
        {
            MappedZones+=Zone.HasStockRow;
            DisplayZones[NextZone++]=Zone;
            ZoneSlice=0;
        }
        break;
    }
    if (NextZone == ZoneCount)
    {
        UE_LOG(LogTemp, Display, TEXT("MPR_FLOOR_INVENTORY zones=%d pallets=%d changed=%d"), MappedZones, MappedZones * 2, UpdatedPallets);
        auto Done = MoveTemp(Completion);
        Done(MappedZones);
    }
}

void FMPRFloorInventory::SetVisible(bool Visible)
{
    if (bVisible==Visible) return;
    bVisible=Visible;
    for (const auto& Weak : FloorComponents)
        if (auto* Component=Weak.Get()) Component->SetVisibility(Visible);
}

bool FMPRFloorInventory::VisibleGeometry(int32 Zone,int32 Side,FTransform& Pose,FBox& LocalBounds) const
{
    if (!bVisible || Zone<0 || Zone>=ZoneCount || Side<0 || Side>=2 || !DisplayZones[Zone].HasStockRow) return false;
    const auto& Pallet=DisplayZones[Zone].Pallets[Side];
    auto* Component=Pallet.Component.Get();
    if (!Component || !Component->IsVisible() || Component->bHiddenInGame || Component->GetOwner()->IsHidden() ||
        !Component->GetStaticMesh() || !Component->GetInstanceTransform(Pallet.Instance,Pose,true) ||
        !Pose.GetLocation().Equals(FVector(PalletX[Side],Bindings[Zone].Y,0),.1)) return false;
    const FBox MeshBounds=Component->GetStaticMesh()->GetBoundingBox();
    LocalBounds=DisplayZones[Zone].Occupied?MeshBounds:GHSLocationInventory::FloorPalletBaseBounds(MeshBounds);
    return LocalBounds.IsValid!=0;
}

bool FMPRFloorInventory::PickRay(const FVector& Origin,const FVector& Direction,FMPRInventoryHit& Hit) const
{
    int32 BestZone=INDEX_NONE,BestSide=INDEX_NONE;
    double Closest=Hit.Distance;
    FBox BestBounds(ForceInit);
    for (int32 Zone=0;Zone<ZoneCount;++Zone)
    for (int32 Side=0;Side<2;++Side)
    {
        FTransform Pose;
        FBox LocalBounds(ForceInit);
        double Distance;
        if (!VisibleGeometry(Zone,Side,Pose,LocalBounds) ||
            !GHSTwinSelection::IntersectBox(Origin,Direction,Pose,LocalBounds,Distance) || Distance>=Closest) continue;
        Closest=Distance;
        BestZone=Zone;
        BestSide=Side;
        BestBounds=LocalBounds.TransformBy(Pose);
    }
    if (BestZone==INDEX_NONE) return false;
    const auto& Binding=Bindings[BestZone];
    Hit.Distance=Closest;
    Hit.Bounds=BestBounds;
    Hit.OwnerIndex=BestZone;
    Hit.SlotIndex=BestSide;
    Hit.bFloor=true;
    Hit.SetMaterial(FString::Printf(TEXT("MPR-FLOOR:%s:%d"),Binding.WmsId,BestSide+1),Binding.Code,Binding.WmsId);
    const auto& Inventory=Hit.Selection->GetObjectField(TEXT("inventory"));
    Inventory->SetBoolField(TEXT("area"),true);
    auto Floor=MakeShared<FJsonObject>();
    Floor->SetNumberField(TEXT("sequence"),BestSide+1);
    Floor->SetNumberField(TEXT("palletCount"),2);
    Inventory->SetObjectField(TEXT("floor"),Floor);
    return true;
}

bool FMPRFloorInventory::Resolve(const FMPRInventoryHit& Hit,FBox& OutBounds) const
{
    FTransform Pose;
    FBox LocalBounds(ForceInit);
    if (!Hit.bFloor || !VisibleGeometry(Hit.OwnerIndex,Hit.SlotIndex,Pose,LocalBounds) ||
        Hit.LocationId!=Bindings[Hit.OwnerIndex].WmsId) return false;
    OutBounds=LocalBounds.TransformBy(Pose);
    return true;
}
