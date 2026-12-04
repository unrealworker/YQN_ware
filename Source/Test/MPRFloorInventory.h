#pragma once

#include "CoreMinimal.h"
#include "Containers/StaticArray.h"

class UHierarchicalInstancedStaticMeshComponent;
struct FWarehouseLocationSnapshot;

/** Inventory for the pairs of floor pallets labelled in the 1120 MPR CAD. */
class FMPRFloorInventory
{
public:
    bool Queue(const FWarehouseLocationSnapshot& Snapshot, TFunction<void(int32)> OnApplied);
    void Tick(UWorld* World);

private:
    struct FPallet
    {
        TWeakObjectPtr<UHierarchicalInstancedStaticMeshComponent> Component;
        int32 Instance = INDEX_NONE;
        bool Ambiguous = false;
    };
    struct FZone
    {
        FPallet Pallets[2];
        bool HasStockRow = false;
        bool Occupied = false;
    };
    static constexpr int32 ZoneCount = 44;
    TStaticArray<FZone, ZoneCount> Zones;
    void Bind(UHierarchicalInstancedStaticMeshComponent* Component);
    int32 NextLevel = 0;
    int32 NextActor = 0;
    bool Indexed = false;
    int32 NextZone = 0;
    int32 MappedZones = 0;
    int32 UpdatedPallets = 0;
    FDateTime LastRead;
    TFunction<void(int32)> Completion;
};
