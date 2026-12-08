#pragma once

#include "CoreMinimal.h"

namespace WarehouseInventoryFrameSlice
{
    inline constexpr int32 FramesPerRack = 4;

    inline int32 Boundary(int32 Count, int32 CompletedFrames)
    {
        return int32(int64(Count) * CompletedFrames / FramesPerRack);
    }
}
