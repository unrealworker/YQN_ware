#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

/** A displayed MPR slot. Indices identify the physical slot across snapshot refreshes. */
struct FMPRInventoryHit
{
    TSharedPtr<FJsonObject> Selection;
    FString LocationId;
    FBox Bounds{ForceInit};
    double Distance=TNumericLimits<double>::Max();
    int32 OwnerIndex=INDEX_NONE;
    int32 SlotIndex=INDEX_NONE;
    bool bFloor=false;

    void SetMaterial(const FString& SceneId,const FString& Code,const FString& Id)
    {
        LocationId=Id;
        Selection=MakeShared<FJsonObject>();
        Selection->SetStringField(TEXT("id"),SceneId);
        Selection->SetStringField(TEXT("kind"),TEXT("material"));
        Selection->SetStringField(TEXT("type"),bFloor?TEXT("floor"):TEXT("pallet"));
        Selection->SetStringField(TEXT("title"),Code);
        Selection->SetStringField(TEXT("locationCode"),Code);
        Selection->SetBoolField(TEXT("businessBound"),true);
        auto Vec=[](FVector V) -> TArray<TSharedPtr<FJsonValue>>
        {
            return {MakeShared<FJsonValueNumber>(V.X),MakeShared<FJsonValueNumber>(V.Y),MakeShared<FJsonValueNumber>(V.Z)};
        };
        Selection->SetArrayField(TEXT("worldPosition"),Vec(Bounds.GetCenter()));
        Selection->SetArrayField(TEXT("extent"),Vec(Bounds.GetExtent()));
        auto Inventory=MakeShared<FJsonObject>();
        Inventory->SetStringField(TEXT("warehouseId"),TEXT("66"));
        Inventory->SetStringField(TEXT("mappingStatus"),TEXT("mapped"));
        Inventory->SetStringField(TEXT("locationCode"),Code);
        Inventory->SetStringField(TEXT("locationId"),Id);
        Selection->SetObjectField(TEXT("inventory"),Inventory);
    }
};
