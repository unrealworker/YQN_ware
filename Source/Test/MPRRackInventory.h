#pragma once

#include "CoreMinimal.h"
#include "Async/Future.h"
#include "InstanceDataTypes.h"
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
    void Tick(UWorld* World, TOptional<FVector> ViewLocation = {});
    void SetVisible(bool Visible);
    void SetPlanView(bool bEnable);
    TSharedPtr<FJsonObject> Pick(const FVector& Origin, const FVector& Direction) const;
    bool PickRay(const FVector& Origin,const FVector& Direction,FMPRInventoryHit& InOutNearest) const;
    bool Resolve(const FMPRInventoryHit& Hit,FBox& OutBounds) const;
    int32 GetMapped() const { return Mapped; }
    int32 GetOccupied() const { return Occupied; }

private:
    struct FDefinitions;
    struct FCartonRun
    {
        uint16 FirstSlot;
        uint8 Length;
    };
    struct FResolvedRack
    {
        int32 Mapped=0;
        TArray<int32> Slots;
        TArray<int32> StockRows;
        TArray<int32> PlanSlots;
        TArray<int32> PlanPickSlots;
        TArray<FCartonRun> CartonRuns;
        const TArray<int32>& VisibleSlots(bool bPlan) const { return bPlan?PlanSlots:Slots; }
    };
    struct FPlacedRack
    {
        TWeakObjectPtr<UInstancedStaticMeshComponent> Support;
        TWeakObjectPtr<UInstancedStaticMeshComponent> RenderedSupport;
        TMap<int32,TWeakObjectPtr<UInstancedStaticMeshComponent>> CargoByMesh;
        struct FRunInstances
        {
            TWeakObjectPtr<UInstancedStaticMeshComponent> Component;
            TArray<FPrimitiveInstanceId> Ids;
        };
        TMap<int32,FRunInstances> RunsByLength;
        FTransform Pose;
        bool Found=false;
        bool Ambiguous=false;
        FResolvedRack Stock;
        bool bShowingPlan=false;
        bool bShowingRuns=false;
        TSharedPtr<const FWarehouseLocationSnapshot> DisplayedSnapshot;
        bool IsCargoVisible(int32 MeshIndex,int32 Slot,int32 LevelCount) const;
    };
    TFuture<TSharedPtr<FDefinitions>> LoadingDefinitions;
    TSharedPtr<FDefinitions> Definitions;
    TSharedPtr<FStreamableHandle> LoadingMesh;
    TArray<UStaticMesh*> LoadedMeshes; // Kept resident by LoadingMesh.
    bool bRunMeshesAvailable=false;
    TFuture<TArray<FResolvedRack>> Resolving;
    TArray<FResolvedRack> Resolved;
    TSharedPtr<const FWarehouseLocationSnapshot> Pending;
    TFunction<void(bool)> Done;
    TArray<FPlacedRack> Placed;
    using FRunPoolKey = TTuple<TWeakObjectPtr<UInstancedStaticMeshComponent>,FIntVector>;
    TMap<FRunPoolKey,TWeakObjectPtr<UInstancedStaticMeshComponent>> RunPool;
    TOptional<FVector> ViewOrigin;
    bool bAllBinsDistant=false;
    TArray<TWeakObjectPtr<UInstancedStaticMeshComponent>> Supports;
    int32 NextLevel=0,NextActor=0,NextComponent=0,NextInstance=0,NextRack=0;
    int32 Mapped=0,Occupied=0;
    int32 ApplyFrames=0;
    int32 NextViewRack=INDEX_NONE;
    double MaxApplyMs=0;
    bool bVisible=true;
    bool bPlanView=false;

    void BindInstance(UInstancedStaticMeshComponent* Support,int32 Instance);
    void ApplyRack(int32 Index);
    void UpdateCargo(int32 Index,bool bStockChanged);
    void ClearRuns(int32 Index);
    void AddRuns(int32 Index,UInstancedStaticMeshComponent* Support);
};
