#pragma once

#include "CoreMinimal.h"
#include "Async/Future.h"
#include "MPRInventoryHit.h"

class FJsonObject;
struct FStreamableHandle;
class UInstancedStaticMeshComponent;
class UStaticMesh;
struct FWarehouseLocationSnapshot;

/** Projects only the WMS slots verified against a placed MPR rack and its beams. */
class FMPRRackInventory
{
public:
    FMPRRackInventory();
    ~FMPRRackInventory();
    void Queue(TSharedPtr<const FWarehouseLocationSnapshot> Snapshot, TFunction<void(bool)> Completion);
    void Tick(UWorld* World);
    void SetVisible(bool Visible);
    void SetPlanView(bool bEnable);
    TSharedPtr<FJsonObject> Pick(const FVector& Origin, const FVector& Direction) const;
    bool PickRay(const FVector& Origin,const FVector& Direction,FMPRInventoryHit& InOutNearest) const;
    bool Resolve(const FMPRInventoryHit& Hit,FBox& OutBounds) const;
    int32 GetMapped() const { return Mapped; }
    int32 GetOccupied() const { return Occupied; }

private:
    struct FDefinitions;
    struct FResolvedRack
    {
        int32 Mapped=0;
        TArray<int32> Slots;
        TArray<int32> StockRows;
        TArray<int32> PlanSlots;
        TArray<int32> PlanPickSlots;
    };
    struct FPlacedRack
    {
        TWeakObjectPtr<UInstancedStaticMeshComponent> Support;
        TMap<int32,TWeakObjectPtr<UInstancedStaticMeshComponent>> CargoByMesh;
        FTransform Pose;
        bool Found=false;
        bool Ambiguous=false;
        FResolvedRack Stock;
        TArray<int32> DrawnSlots;
        bool bShowingPlan=false;
        TSharedPtr<const FWarehouseLocationSnapshot> DisplayedSnapshot;
        bool IsCargoVisible(int32 MeshIndex,int32 SlotIndex) const;
    };
    TFuture<TSharedPtr<FDefinitions>> LoadingDefinitions;
    TSharedPtr<FDefinitions> Definitions;
    TSharedPtr<FStreamableHandle> LoadingMesh;
    TFuture<TArray<FResolvedRack>> Resolving;
    TArray<FResolvedRack> Resolved;
    TSharedPtr<const FWarehouseLocationSnapshot> Pending;
    TFunction<void(bool)> Done;
    TArray<FPlacedRack> Placed;
    TArray<TWeakObjectPtr<UInstancedStaticMeshComponent>> Supports;
    int32 NextLevel=0,NextActor=0,NextComponent=0,NextInstance=0,NextRack=0;
    int32 Mapped=0,Occupied=0;
    int32 ApplyFrames=0;
    int32 RackSlice=0;
    int32 NextViewRack=INDEX_NONE;
    double MaxApplyMs=0;
    bool bVisible=true;
    bool bPlanView=false;

    void BindInstance(UInstancedStaticMeshComponent* Support,int32 Instance);
    void AcceptRack(int32 Index);
    TArray<int32,TInlineAllocator<6>> PreviousInstanceCounts;
    bool BeginCargoUpdate(int32 Index,bool bSliced);
    void RemoveOldSlice(int32 Index);
    void AddCargoRange(int32 Index,TConstArrayView<UStaticMesh*> Meshes,int32 Start,int32 End);
};
