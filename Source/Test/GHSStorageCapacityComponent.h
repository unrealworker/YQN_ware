#pragma once

#include "CoreMinimal.h"
#include "Async/Future.h"
#include "Components/ActorComponent.h"
#include "TimerManager.h"
#include "GHSLocationInventory.h"
#include "GHSStorageCapacityComponent.generated.h"

class UPrimitiveComponent;
class UInstancedStaticMeshComponent;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UStaticMesh;
struct FWarehouseLocationSnapshot;
struct FGHSSceneStockBindings;
struct FGHSSceneStockDelta;

/** Matches the integer material permutation. The midpoint makes 0 and 1 exact. */
namespace GHSStorageCapacity
{
    TEST_API int32 SlotRank(int32 GlobalSlot, int32 TotalSlots);
    TEST_API bool IsSlotVisible(int32 GlobalSlot, int32 TotalSlots, float Capacity);
    TEST_API float ClampCapacity(float Value, float Previous);
}

/** Controls full-load HISM assets without changing instances or rebuilding their trees. */
UCLASS(ClassGroup=(GHS), meta=(BlueprintSpawnableComponent))
class TEST_API UGHSStorageCapacityComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UGHSStorageCapacityComponent();
    bool bDeferWorldInitialization=false;
    /** Idempotent setup; call after the map's storage components are registered. */
    UFUNCTION(BlueprintCallable, Category="Warehouse Storage")
    bool InitializeForWorld();
    void ResetForWorld();
    /** Legacy Blueprint entry point. Live inventory defines the displayed cargo. */
    UFUNCTION(BlueprintCallable, Category="Warehouse Storage")
    void SetCapacity(float Rack, float Floor);
    UFUNCTION(BlueprintCallable, Category="Warehouse Storage")
    void SetStorageVisible(bool bVisible);
    /** World-space point; true for unrelated components. Hidden cargo never hits. */
    UFUNCTION(BlueprintPure, Category="Warehouse Storage")
    bool IsStorageHitVisible(UPrimitiveComponent* Component, int32 InstanceIndex, const FVector& WorldPoint) const;
    UFUNCTION(BlueprintPure, Category="Warehouse Storage")
    FString GetReportJson() const;
    float GetRackCapacity() const { return RackCapacity; }
    float GetFloorCapacity() const { return FloorCapacity; }
    bool IsStorageVisible() const { return bStorageVisible; }
    bool HasRealInventory() const { return !InstancesByLocation.IsEmpty(); }
    /** Apply changes from an immutable, complete warehouse response under a per-frame budget. */
    bool QueueInventorySnapshot(TSharedPtr<const FWarehouseLocationSnapshot> Snapshot,TFunction<void(int32)> OnApplied);
    EGHSInventoryState EffectiveInventoryState(const FGHSLocationInventory::FLocation& Location) const;
    bool IsReplayLocationHidden(const FGHSLocationInventory::FLocation& Location) const;
    bool ShowsFloorZoneCargo(UPrimitiveComponent* Component,int32 Instance) const;
    /** Called by the existing bounded scene transform audit; no additional tick or world scan. */
    void VerifyInventoryInstance(UInstancedStaticMeshComponent* Component,int32 Instance,const FTransform& WorldTransform);
    /** Resolve a recorded source to its exact CAD slot, independently of current occupancy. */
    bool ResolveReplaySlot(UInstancedStaticMeshComponent* Component,int32 Instance,const FString& CadId,
        int32 Level,int32 Column,const FString& LocationId,const FString& LocationCode,int32& Slot,FBox& WorldBounds) const;
    bool SetReplaySlotHidden(UInstancedStaticMeshComponent* Component,int32 Instance,int32 Slot,bool bHidden);

protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
    virtual void TickComponent(float DeltaTime,ELevelTick TickType,FActorComponentTickFunction* ThisTickFunction) override;

private:
    struct FSlot { FBox Bounds; int32 Index=0,Level=0,Column=0; };
    struct FGroup
    {
        TWeakObjectPtr<UInstancedStaticMeshComponent> Component;
        TArray<FSlot> Slots;
        TArray<FGHSInventoryMask> InventoryMasks;
        TArray<FString> InventoryCadIds;
        TMap<int32,uint64> ReplayHiddenSlots;
        TMap<int32,FString> ZoneByInstance;
        TSet<int32> VisibleZoneInstances;
        TArray<float> OriginalCustomData;
        int32 OriginalCustomDataFloats=0;
        int32 BaseSlot=0, SlotsPerInstance=0, InstanceCount=0;
        bool bRack=false;
        bool bRestoreAlwaysShadowInvalidation=false;
    };
    static bool WriteInstanceMask(FGroup& Group,int32 Instance,bool bMarkDirty=true);
    bool RefreshInventoryMask(FGroup& Group,int32 Instance,const FTransform& Transform,bool bMarkDirty);
    struct FBoundInstance
    {
        const FGHSLocationInventory::FLocation* Location=nullptr;
        FIntPoint GroupAndInstance=FIntPoint(INDEX_NONE,INDEX_NONE);
        int32 Slot=INDEX_NONE;
        EGHSInventoryState State=EGHSInventoryState::Unknown;
    };
    TMap<FString,FBoundInstance> InstancesByLocation;
    TMap<FString,TArray<FIntPoint>> FloorInstancesByCode;
    void BuildSnapshotBindings();
    TSharedPtr<const FGHSSceneStockBindings> SnapshotBindings;
    TSharedPtr<const TArray<EGHSInventoryState>> AppliedSnapshotStates;
    TSharedPtr<FGHSSceneStockDelta> PendingSnapshotDelta;
    TFuture<TSharedRef<FGHSSceneStockDelta>> SnapshotDiff;
    TMap<FString,EGHSInventoryState> SnapshotZoneStates;
    TFunction<void(int32)> SnapshotCompletion;
    int32 NextSnapshotChange=0,NextZonePallet=0;
    FDateTime LatestSnapshotRead;
    TArray<FGroup> Groups;
    void InstallRackJoints(const TMap<FString,TSharedPtr<FJsonObject>>& CadGroups);
    void RemoveRackJoints();
    UPROPERTY(Transient) TMap<TObjectPtr<UInstancedStaticMeshComponent>,TObjectPtr<UStaticMesh>> OriginalRackMeshes;
    UPROPERTY(Transient) TArray<TObjectPtr<UInstancedStaticMeshComponent>> RackJointComponents;
    TMap<TWeakObjectPtr<UPrimitiveComponent>,int32> GroupByComponent;
    UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInstanceDynamic>> RackMaterials;
    UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInstanceDynamic>> FloorMaterials;
    UPROPERTY(Transient) TArray<TObjectPtr<UMaterialInterface>> SourceMaterials;
    TArray<TPair<TWeakObjectPtr<UInstancedStaticMeshComponent>,int32>> SourceMaterialSlots;
    const float RackCapacity=0.f, FloorCapacity=0.f;
    int32 RackTotalSlots=0, FloorTotalSlots=0;
    int32 BoundInventorySlots=0,EmptyInventorySlots=0,OccupiedInventorySlots=0;
    uint64 InitializationScans=0, ParameterWrites=0, CapacityUpdates=0;
    bool bStorageVisible=true, bInitialized=false;
    FString InitializationError;
};
