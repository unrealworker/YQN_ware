#pragma once

#include "CoreMinimal.h"

/** Owns only temporary rendering overrides on the original inventory components. */
class FGHSPlanProxy
{
public:
    explicit FGHSPlanProxy(UWorld& World, int32 Method = 1);
    ~FGHSPlanProxy();
    int32 GetMethod() const;
    void Update(float CmPerPixel, float Near, float Far, float DeltaSeconds);
    FString Report() const;

private:
    struct FState;
    TUniquePtr<FState> State;
};
