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
    int32 JsonStart = 0;
    int32 JsonSize = 0;
};

/** Published only after validating the entire warehouse response. */
struct FWarehouseLocationSnapshot
{
    FString WarehouseId;
    FString SourceReadAtUtc;
    FString SourceMode, SourcePartition, Freshness, CompleteThrough;
    TArray<FWarehouseLocationStock> Locations;
    /** Filter the full warehouse before applying the cursor and page limit. */
    TSharedPtr<FJsonObject> Page(const FString& Cursor, int32 Limit,
        TOptional<EGHSInventoryState> StateFilter = {}) const;
    /** Original cached row and source metadata; never fabricates individual SKU items. */
    TSharedPtr<FJsonObject> Location(const FString& Id) const;
    const FWarehouseLocationStock* FindByCode(const FString& Code) const;
    const FWarehouseLocationStock* FindById(const FString& Id) const;

    FWarehouseLocationSnapshot() = default;
    FWarehouseLocationSnapshot(const FWarehouseLocationSnapshot&) = delete;
    FWarehouseLocationSnapshot& operator=(const FWarehouseLocationSnapshot&) = delete;

private:
    friend struct FWarehouseLocationSnapshotBuilder;
    TArray<int32> PageOrder;
    // Each location occurs in exactly one state index, in the same numeric ID order.
    TArray<int32> StatePageOrder[3];
    TSharedPtr<FArchive> Backing;
    mutable FCriticalSection ReadLock;
    TSharedPtr<FJsonObject> ReadRow(const FWarehouseLocationStock& Row, TArray<UTF8CHAR>& Bytes) const;
    TSharedRef<FJsonObject> SourceEnvelope() const;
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
    /** Worker thread only. Reads the newest complete response in this warehouse's directory. */
    FWarehouseLocationSnapshotResult LoadCached(const FString& Directory, const FString& WarehouseId);
    /** Start on the game thread. Completion is delivered once on that thread, also on cancellation. */
    FHttpRequestPtr Fetch(const FString& Origin, const FString& WarehouseId, const FString& BearerToken,
        TFunction<void(FWarehouseLocationSnapshotResult)> OnComplete, const FString& CacheDirectory);
}
