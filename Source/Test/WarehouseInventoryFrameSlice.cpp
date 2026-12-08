#include "WarehouseInventoryFrameSlice.h"
#include "HAL/IConsoleManager.h"

namespace WarehouseInventoryFrameSlice
{
    static TAutoConsoleVariable<float> SyncSpeed(
        TEXT("warehouse.InventorySync.Speed"), 1.f,
        TEXT("Per-frame inventory work multiplier for GHS and MPR (0.05 to 8; 1 uses the original budgets)."));

    float Speed()
    {
        const float Value = SyncSpeed.GetValueOnGameThread();
        return FMath::IsFinite(Value) ? FMath::Clamp(Value, .05f, 8.f) : 1.f;
    }

    double Deadline(double BaseMilliseconds)
    {
        return FPlatformTime::Seconds() + BaseMilliseconds * Speed() / 1000.;
    }

    int32 ScaledCount(int32 BaseCount)
    {
        return FMath::Max(1, FMath::RoundToInt(BaseCount * Speed()));
    }
}
