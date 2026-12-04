#pragma once

#include "CoreMinimal.h"
#include "GHSLocationInventory.h"
#include "Interfaces/IHttpRequest.h"

struct FWarehouseLocationStock
{
    FString Id;
    FString Code;
    FString AreaId;
    EGHSInventoryState State = EGHSInventoryState::Unknown;
    TOptional<int64> Quantity;
};

/** Published only after validating the entire warehouse response. */
struct FWarehouseLocationSnapshot
{
    FString WarehouseId;
    FString SourceReadAtUtc;
    TArray<FWarehouseLocationStock> Locations;
    const FWarehouseLocationStock* FindByCode(const FString& Code) const;
    const FWarehouseLocationStock* FindById(const FString& Id) const;

    FWarehouseLocationSnapshot() = default;
    FWarehouseLocationSnapshot(const FWarehouseLocationSnapshot&) = delete;
    FWarehouseLocationSnapshot& operator=(const FWarehouseLocationSnapshot&) = delete;

private:
    friend struct FWarehouseLocationSnapshotBuilder;
    // Views point into immutable row strings and never own a second copy.
    TMap<FStringView, int32> ById;
    TMap<FStringView, int32> ByCode;
};

struct FWarehouseLocationSnapshotResult
{
    TSharedPtr<const FWarehouseLocationSnapshot> Snapshot;
    FString Error;
    int32 Status = 0;
    double RetryAfterSeconds = 0;
};

namespace WarehouseLocationSnapshot
{
    FWarehouseLocationSnapshotResult Parse(TConstArrayView<uint8> Utf8, const FString& WarehouseId);
    /** Start on the game thread. Completion is delivered once on that thread, also on cancellation. */
    FHttpRequestPtr Fetch(const FString& Origin, const FString& WarehouseId, const FString& BearerToken,
        TFunction<void(FWarehouseLocationSnapshotResult)> OnComplete);
}
