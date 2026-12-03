#include "GHSStorageCapacityComponent.h"
#include "Algo/AllOf.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/ConstructorHelpers.h"
#include <numeric>

namespace GHSStorageCapacity
{
int32 SlotRank(int32 GlobalSlot,int32 TotalSlots)
{
    if (TotalSlots<=0 || GlobalSlot<0 || GlobalSlot>=TotalSlots) return INDEX_NONE;
    int32 Multiplier=97;
    if (TotalSlots%97==0)
    {
        Multiplier=101;
        while (std::gcd(Multiplier,TotalSlots)!=1) Multiplier+=2;
    }
    return int32((int64(GlobalSlot)*Multiplier+17)%TotalSlots);
}
bool IsSlotVisible(int32 GlobalSlot,int32 TotalSlots,float Capacity)
{
    const int32 Rank=SlotRank(GlobalSlot,TotalSlots);
    return Rank>=0 && FMath::IsFinite(Capacity)
        && Rank<FMath::FloorToInt(FMath::Clamp(Capacity,0.f,1.f)*TotalSlots+.5f);
}
float ClampCapacity(float Value,float Previous)
{
    return FMath::IsFinite(Value)?FMath::Clamp(Value,0.f,1.f):Previous;
}
}

UGHSStorageCapacityComponent::UGHSStorageCapacityComponent()
{
    PrimaryComponentTick.bCanEverTick=false;
    static ConstructorHelpers::FObjectFinder<UMaterialInterface> BeamMaterial(
        TEXT("/Game/GHSZcoolSmartFactory/Materials/M_Zcool_SoftBlue.M_Zcool_SoftBlue"));
    RackBeamMaterial = BeamMaterial.Object;
}

void UGHSStorageCapacityComponent::BeginPlay()
{
    Super::BeginPlay();
    if(!bDeferWorldInitialization)InitializeForWorld();
}

bool UGHSStorageCapacityComponent::InitializeForWorld()
{
    if(bInitialized) return true;
    if(!GetWorld()) return false;
    FString Text;
    TSharedPtr<FJsonObject> Root;
    if(!FFileHelper::LoadFileToString(Text,*(FPaths::ProjectContentDir()/TEXT("GHSTwinUI/data/storage-capacity.json")))
        || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Root) || !Root.IsValid())
    { InitializationError=TEXT("Missing or invalid storage-capacity.json"); return false; }
    const TArray<TSharedPtr<FJsonValue>>* Definitions=nullptr;
    const TArray<TSharedPtr<FJsonValue>>* Meshes=nullptr;
    double RackCount=0,FloorCount=0;
    if(!Root->TryGetNumberField(TEXT("rack_total_slots"),RackCount)
        || !Root->TryGetNumberField(TEXT("floor_total_slots"),FloorCount)
        || !Root->TryGetArrayField(TEXT("groups"),Definitions)
        || !Root->TryGetArrayField(TEXT("meshes"),Meshes))
    { InitializationError=TEXT("Storage metadata is incomplete"); return false; }
    RackTotalSlots=int32(RackCount); FloorTotalSlots=int32(FloorCount);
    const auto Inventory=FGHSLocationInventory::Shared();
    TMap<FString,FString> ZoneByCad;
    TMap<FString,FIntPoint> FloorPointByCad;
    for(const auto& Pair:Inventory->GetFloorZones())
    {
        for(const FString& CadId:Pair.Value.CadIds) ZoneByCad.Add(CadId,Pair.Key);
        if(!Pair.Value.LocationId.IsEmpty()) ReservedFloorCodeById.Add(Pair.Value.LocationId,Pair.Key);
    }
    TMap<FString,TSharedPtr<FJsonObject>> CadGroups;
    TMap<FString,FString> InventoryMaterials;
    FString ExtraText;TSharedPtr<FJsonObject> Extra;
    const FString DataRoot=FPaths::ProjectContentDir()/TEXT("GHSTwinUI/data");
    if(FFileHelper::LoadFileToString(ExtraText,*(DataRoot/TEXT("scene-bindings.json")))
        && FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(ExtraText),Extra) && Extra)
    {
        const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
        if(Extra->TryGetArrayField(TEXT("groups"),Rows)) for(const auto& Value:*Rows)
        {
            const auto Row=Value->AsObject();FString Mesh;
            if(Row && Row->TryGetStringField(TEXT("mesh"),Mesh)) CadGroups.Add(Mesh,Row);
        }
    }
    Extra.Reset();ExtraText.Empty();
    if(FFileHelper::LoadFileToString(ExtraText,*(DataRoot/TEXT("inventory-materials.json")))
        && FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(ExtraText),Extra) && Extra)
    {
        const TSharedPtr<FJsonObject>* Materials=nullptr;double Version=0;
        if(Extra->TryGetNumberField(TEXT("schemaVersion"),Version) && Version==1 && Extra->TryGetObjectField(TEXT("materials"),Materials))
            for(const auto& Entry:(*Materials)->Values) {FString Path;if(Entry.Value->TryGetString(Path)) InventoryMaterials.Add(FString(Entry.Key.ToView()),Path);}
    }
    TMap<FString,TSharedPtr<FJsonObject>> GroupsByTag,MeshesByName;
    for(const auto& Value:*Definitions)
        if(const auto Definition=Value->AsObject(); Definition.IsValid())
            GroupsByTag.Add(TEXT("GHSStorageGroup:")+Definition->GetStringField(TEXT("actor")),Definition);
    for(const auto& Value:*Meshes)
        if(const auto Definition=Value->AsObject(); Definition.IsValid())
            MeshesByName.Add(Definition->GetStringField(TEXT("name")),Definition);
    TMap<UMaterialInterface*,UMaterialInstanceDynamic*> RackCache,FloorCache;
    ++InitializationScans;
    for(TActorIterator<AActor> Actor(GetWorld());Actor;++Actor)
    {
        TInlineComponentArray<UInstancedStaticMeshComponent*> Components(*Actor);
        for(auto* Component:Components)
        {
            if(!Component->GetStaticMesh()) continue;
            TSharedPtr<FJsonObject> Definition;
            for(const FName& Tag:Component->ComponentTags)
                if(const auto* Found=GroupsByTag.Find(Tag.ToString())) { Definition=*Found; break; }
            if(!Definition.IsValid()) continue;
            const FString MeshName=Component->GetStaticMesh()->GetName();
            const auto* Mesh=MeshesByName.Find(MeshName);
            if(!Mesh || MeshName!=Definition->GetStringField(TEXT("mesh"))
                || Component->GetInstanceCount()!=Definition->GetIntegerField(TEXT("count")))
            { InitializationError=TEXT("A storage component does not match its complete-slot metadata: ")+Component->GetPathName(); continue; }
            FGroup Group;
            Group.Component=Component;
            Group.bRack=Definition->GetStringField(TEXT("kind"))==TEXT("rack");
            Group.BaseSlot=Definition->GetIntegerField(TEXT("base_slot"));
            Group.SlotsPerInstance=Definition->GetIntegerField(TEXT("slots_per_instance"));
            Group.InstanceCount=Component->GetInstanceCount();
            const TArray<TSharedPtr<FJsonValue>>* Slots=nullptr;
            if((*Mesh)->TryGetArrayField(TEXT("slots"),Slots))
                for(const auto& Value:*Slots)
                {
                    const auto Slot=Value->AsObject();
                    const auto& Low=Slot->GetArrayField(TEXT("min_cm"));
                    const auto& High=Slot->GetArrayField(TEXT("max_cm"));
                    if(Low.Num()!=3 || High.Num()!=3) continue;
                    FSlot Item;
                    Item.Index=Slot->GetIntegerField(TEXT("index"));
                    Item.Level=Slot->GetIntegerField(TEXT("level"));Item.Column=Slot->GetIntegerField(TEXT("column"));
                    Item.Bounds=FBox(FVector(Low[0]->AsNumber(),Low[1]->AsNumber(),Low[2]->AsNumber()),
                        FVector(High[0]->AsNumber(),High[1]->AsNumber(),High[2]->AsNumber()));
                    Group.Slots.Add(Item);
                }
            if(Group.bRack && Group.Slots.Num()!=Group.SlotsPerInstance)
            { InitializationError=TEXT("Incomplete local rack slots: ")+MeshName; continue; }
            bool bMaterialsReady=true;
            for(int32 Slot=Group.bRack?3:0;Slot<Component->GetNumMaterials();++Slot)
            {
                float Existing=0;
                UMaterialInterface* Material=Component->GetMaterial(Slot);
                if(!Material || !Material->GetScalarParameterValue(FMaterialParameterInfo(TEXT("StorageCapacity")),Existing))
                    bMaterialsReady=false;
            }
            if(!bMaterialsReady)
            { InitializationError=TEXT("Missing capacity mask material: ")+Component->GetPathName(); continue; }
            // A group gets inventory bits only when every cargo material supports the same contract.
            TMap<int32,UMaterialInterface*> Replacements;
            bool bInventoryMaterialsReady=Inventory->IsReady() && Group.SlotsPerInstance>0 && Group.SlotsPerInstance<=36;
            for(int32 Slot=Group.bRack?3:0;Slot<Component->GetNumMaterials() && bInventoryMaterialsReady;++Slot)
            {
                UMaterialInterface* Source=Component->GetMaterial(Slot);
                const FString* Path=Source?InventoryMaterials.Find(Source->GetPathName()):nullptr;
                UMaterialInterface* Replacement=Path?LoadObject<UMaterialInterface>(nullptr,**Path):nullptr;
                float Marker=0,CapacityValue=0;
                if(!Replacement || !Replacement->GetScalarParameterValue(FMaterialParameterInfo(TEXT("InventoryMaskVersion")),Marker) || Marker!=1.f
                    || !Replacement->GetScalarParameterValue(FMaterialParameterInfo(TEXT("StorageCapacity")),CapacityValue)) bInventoryMaterialsReady=false;
                else Replacements.Add(Slot,Replacement);
            }
            Group.InventoryMasks.SetNum(Group.InstanceCount);
            Group.InventoryCadIds.SetNum(Group.InstanceCount);
            if(bInventoryMaterialsReady)
            {
                FString SourceMesh;Definition->TryGetStringField(TEXT("source_mesh"),SourceMesh);
                const auto* CadGroup=CadGroups.Find(SourceMesh);
                const TArray<TSharedPtr<FJsonValue>>* CadInstances=nullptr;
                if(CadGroup && (*CadGroup)->TryGetArrayField(TEXT("instances"),CadInstances) && CadInstances->Num()==Group.InstanceCount)
                    for(int32 Instance=0;Instance<Group.InstanceCount;++Instance)
                    {
                        const auto Cad=(*CadInstances)[Instance]->AsObject();FString Id;const TArray<TSharedPtr<FJsonValue>>* Position=nullptr;
                        FTransform Actual;
                        if(!Cad || !Cad->TryGetStringField(TEXT("id"),Id) || !Cad->TryGetArrayField(TEXT("position_m"),Position) || Position->Num()!=3
                            || !Component->GetInstanceTransform(Instance,Actual,true)) continue;
                        const FVector Expected((*Position)[0]->AsNumber()*100,-(*Position)[1]->AsNumber()*100,(*Position)[2]->AsNumber()*100);
                        if(!Actual.GetLocation().Equals(Expected,.1) || !Inventory->MatchesTransform(Id,MeshName,Actual)) continue;
                        Group.InventoryCadIds[Instance]=Id;
                        if(!Group.bRack && !Inventory->Find(Id,0,0))
                            if(const auto* Zone=ZoneByCad.Find(Id))
                            {
                                if(FloorPointByCad.Contains(Id)) FloorPointByCad[Id]=FIntPoint(INDEX_NONE,INDEX_NONE);
                                else FloorPointByCad.Add(Id,FIntPoint(Groups.Num(),Instance));
                            }
                        auto Bind=[&](int32 LocalSlot,int32 Level,int32 Column)
                        {
                            const auto* Location=Inventory->Find(Id,Level,Column);
                            if(!Location || LocalSlot<0 || LocalSlot>=Group.SlotsPerInstance) return;
                            FBoundInstance& Target=InstancesByLocation.FindOrAdd(Location->Id);
                            if(Target.GroupAndInstance.X==INDEX_NONE)
                            {
                                Target.Location=Location;
                                Target.GroupAndInstance=FIntPoint(Groups.Num(),Instance);
                                Target.Slot=LocalSlot;
                            }
                            else Target.Location=nullptr; // Duplicate scene targets are ambiguous for live updates.
                        };
                        if(Group.bRack) for(const FSlot& Slot:Group.Slots) Bind(Slot.Index,Slot.Level,Slot.Column);
                        else Bind(0,0,0);
                    }
            }
            // Live slot changes dirty the component and update its shadow with the new mask.
            Group.bRestoreAlwaysShadowInvalidation=Component->ShadowCacheInvalidationBehavior==EShadowCacheInvalidationBehavior::Always;
            if(Group.bRestoreAlwaysShadowInvalidation)
                Component->ShadowCacheInvalidationBehavior=EShadowCacheInvalidationBehavior::Auto;
            // Assign once. Slider updates never touch instance data or the HISM tree.
            Group.OriginalCustomDataFloats=Component->NumCustomDataFloats;
            Group.OriginalCustomData=Component->PerInstanceSMCustomData;
            if(Component->NumCustomDataFloats<(bInventoryMaterialsReady?5:1)) Component->SetNumCustomDataFloats(bInventoryMaterialsReady?5:1);
            for(int32 Index=0;Index<Group.InstanceCount;++Index)
            {
                Component->SetCustomDataValue(Index,0,float(Group.BaseSlot+Index*Group.SlotsPerInstance),false);
                if(bInventoryMaterialsReady) for(int32 Word=0;Word<4;++Word)
                    Component->SetCustomDataValue(Index,Word+1,Group.InventoryMasks[Index].Values[Word],false);
            }
            Component->MarkRenderStateDirty();
            auto& Cache=Group.bRack?RackCache:FloorCache;
            auto& Materials=Group.bRack?RackMaterials:FloorMaterials;
            const int32 BeamSlot = Group.bRack && MeshName.StartsWith(TEXT("SM_GHS_V2Rack_CAD24_"))
                ? Component->GetMaterialIndex(TEXT("M_GHS_CADRack_Beam")) : INDEX_NONE;
            for(int32 Slot=0;Slot<Component->GetNumMaterials();++Slot)
            {
                if (Slot == BeamSlot && RackBeamMaterial)
                {
                    // Preserve inheritance from the mesh if this component had no beam override.
                    SourceMaterials.Add(Component->OverrideMaterials.IsValidIndex(Slot)
                        ? Component->OverrideMaterials[Slot].Get() : nullptr);
                    SourceMaterialSlots.Emplace(Component,Slot);
                    Component->SetMaterial(Slot,RackBeamMaterial);
                    continue;
                }
                UMaterialInterface* Original=Component->GetMaterial(Slot);
                UMaterialInterface* Source=bInventoryMaterialsReady && Replacements.Contains(Slot)?Replacements[Slot]:Original;
                float ExistingCapacity=0;
                if(!Source || !Source->GetScalarParameterValue(FMaterialParameterInfo(TEXT("StorageCapacity")),ExistingCapacity)) continue;
                UMaterialInstanceDynamic* Instance=Cache.FindRef(Source);
                if(!Instance)
                {
                    Instance=UMaterialInstanceDynamic::Create(Source,this);
                    Instance->SetScalarParameterValue(TEXT("StorageCapacity"),Group.bRack?RackCapacity:FloorCapacity);
                    ++ParameterWrites;
                    Cache.Add(Source,Instance); Materials.Add(Instance);
                }
                SourceMaterials.Add(Original); SourceMaterialSlots.Emplace(Component,Slot);
                Component->SetMaterial(Slot,Instance);
            }
            GroupByComponent.Add(Component,Groups.Num());
            Groups.Add(MoveTemp(Group));
            Component->SetVisibility(bStorageVisible,false);
        }
    }
    for(const auto& Pair:FloorPointByCad)
    {
        const FIntPoint Point=Pair.Value;
        if(Point.X==INDEX_NONE) continue;
        const FString& Code=ZoneByCad.FindChecked(Pair.Key);
        Groups[Point.X].ZoneByInstance.Add(Point.Y,Code);
        FloorInstancesByCode.FindOrAdd(Code).Add(Point);
    }
    bInitialized=!Groups.IsEmpty();
    if(!bInitialized && InitializationError.IsEmpty()) InitializationError=TEXT("No prepared storage components found in this world");
    return bInitialized;
}

void UGHSStorageCapacityComponent::VerifyInventoryInstance(UInstancedStaticMeshComponent* Component,int32 Instance,const FTransform& Transform)
{
    const int32* GroupIndex=GroupByComponent.Find(Component);
    if(GroupIndex) RefreshInventoryMask(Groups[*GroupIndex],Instance,Transform,true);
}

EGHSInventoryState UGHSStorageCapacityComponent::EffectiveInventoryState(const FGHSLocationInventory::FLocation& Location) const
{
    const FBoundInstance* Target=InstancesByLocation.Find(Location.Id);
    return Target && Target->Location==&Location ? Target->State : EGHSInventoryState::Unknown;
}

bool UGHSStorageCapacityComponent::IsReplayLocationHidden(const FGHSLocationInventory::FLocation& Location) const
{
    const FBoundInstance* Target=InstancesByLocation.Find(Location.Id);
    return Target && Target->Location==&Location &&
        (Groups[Target->GroupAndInstance.X].ReplayHiddenSlots.FindRef(Target->GroupAndInstance.Y) & (uint64(1)<<Target->Slot))!=0;
}

bool UGHSStorageCapacityComponent::ApplyLiveInventory(const FString& Operation,const FJsonObject& Data)
{
    FString Warehouse,Source,ReadTime;
    FDateTime ReadAt;
    if(!bInitialized || !Data.HasTypedField<EJson::String>(TEXT("warehouse_id")) || !Data.TryGetStringField(TEXT("warehouse_id"),Warehouse) || Warehouse!=TEXT("108")
        || !Data.TryGetStringField(TEXT("source_mode"),Source) || (Source!=TEXT("adb") && Source!=TEXT("odps"))
        || !Data.TryGetStringField(TEXT("source_read_at_utc"),ReadTime) || !FDateTime::ParseIso8601(*ReadTime,ReadAt)) return false;

    // Stage each observation before changing any state, including its ordering timestamp.
    TArray<TPair<FBoundInstance*,EGHSInventoryState>> Updates;
    TMap<FString,FZoneObservation> ZoneUpdates;
    auto Stage=[&](const FJsonObject& Row,const FJsonObject& Stock)
    {
        FString Id,Code;
        EGHSInventoryState State;
        if(!Row.HasTypedField<EJson::String>(TEXT("location_id")) || !Row.TryGetStringField(TEXT("location_id"),Id) || Id.IsEmpty()
            || !GHSLocationInventory::ReadLiveState(Stock,State)) return false;
        if(!Row.HasTypedField<EJson::Null>(TEXT("location_code")) &&
            (!Row.HasTypedField<EJson::String>(TEXT("location_code")) || !Row.TryGetStringField(TEXT("location_code"),Code))) return false;
        FString Area;
        const auto* Definition=FGHSLocationInventory::Shared()->GetFloorZones().Find(Code);
        const auto* Reserved=ReservedFloorCodeById.Find(Id);
        const bool bFloor=Definition && Id.Len()<=19 && Id[0]!=TEXT('0') &&
            Algo::AllOf(Id,[](TCHAR C){return C>=TEXT('0') && C<=TEXT('9');})
            && Row.HasTypedField<EJson::String>(TEXT("warehouse_area_id")) && Row.TryGetStringField(TEXT("warehouse_area_id"),Area) && Area==TEXT("513")
            && (Definition->LocationId.IsEmpty() || Definition->LocationId==Id) && (!Reserved || Reserved->Equals(Code,ESearchCase::CaseSensitive))
            && FloorInstancesByCode.Contains(Code) && Definition->Code.Equals(Code,ESearchCase::CaseSensitive);
        // A newer non-zone record must also supersede a delayed first observation of this ID as a zone.
        if(ZoneUpdates.Contains(Id)) return false;
        ZoneUpdates.Add(Id,{bFloor?Code:FString(),ReadAt,State});
        FBoundInstance* Target=InstancesByLocation.Find(Id);
        if(Target && Target->Location && Target->Location->Code.Equals(Code,ESearchCase::CaseSensitive) && Target->LastRead<ReadAt)
            Updates.Emplace(Target,State);
        return true;
    };
    if(Operation==TEXT("page"))
    {
        const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
        if(!Data.TryGetArrayField(TEXT("locations"),Rows) || Rows->Num()>500) return false;
        for(const auto& Value:*Rows)
        {
            const TSharedPtr<FJsonObject>* Row=nullptr;
            const TSharedPtr<FJsonObject>* Stock=nullptr;
            if(!Value || !Value->TryGetObject(Row) || !Row || !Row->IsValid() ||
               !(*Row)->TryGetObjectField(TEXT("inventory"),Stock) || !Stock || !Stock->IsValid() || !Stage(**Row,**Stock)) return false;
        }
    }
    else if(Operation==TEXT("detail"))
    {
        const TSharedPtr<FJsonObject>* Row=nullptr;
        if(!Data.TryGetObjectField(TEXT("inventory"),Row) || !Row || !Row->IsValid() || !Stage(**Row,**Row)) return false;
    }
    else return false;
    TSet<FIntPoint> ChangedInstances;
    for(const auto& Update:ZoneUpdates)
    {
        const auto* Previous=FloorObservationById.Find(Update.Key);
        if(Previous && Previous->ReadAt>=ReadAt) continue;
        if(Previous && !Previous->Code.IsEmpty())
        {
            FloorIdsByCode.FindChecked(Previous->Code).Remove(Update.Key);
            ChangedInstances.Append(FloorInstancesByCode.FindChecked(Previous->Code));
        }
        if(!Update.Value.Code.IsEmpty())
        {
            FloorIdsByCode.FindOrAdd(Update.Value.Code).Add(Update.Key);
            ChangedInstances.Append(FloorInstancesByCode.FindChecked(Update.Value.Code));
        }
        FloorObservationById.Add(Update.Key,Update.Value);
    }
    for(const auto& Update:Updates)
    {
        FBoundInstance& Target=*Update.Key;
        Target.LastRead=ReadAt;
        if(Target.State!=Update.Value)
        {
            Target.State=Update.Value;
            ChangedInstances.Add(Target.GroupAndInstance);
        }
    }
    TSet<int32> DirtyGroups;
    for(const FIntPoint& Target:ChangedInstances)
    {
        if(!Groups.IsValidIndex(Target.X)) continue;
        FGroup& Group=Groups[Target.X];
        auto* Component=Group.Component.Get();
        FTransform Actual;
        if(Component && Component->GetInstanceTransform(Target.Y,Actual,true)
            && RefreshInventoryMask(Group,Target.Y,Actual,false)) DirtyGroups.Add(Target.X);
    }
    for(int32 GroupIndex:DirtyGroups) Groups[GroupIndex].Component->MarkRenderStateDirty();
    return true;
}

bool UGHSStorageCapacityComponent::RefreshInventoryMask(FGroup& Group,int32 Instance,const FTransform& Transform,bool bMarkDirty)
{
    auto* Component=Group.Component.Get();
    if(!Component || !Group.InventoryMasks.IsValidIndex(Instance) || Group.InventoryCadIds[Instance].IsEmpty()) return false;
    auto& Mask=Group.InventoryMasks[Instance];FGHSInventoryMask Desired;
    const auto Inventory=FGHSLocationInventory::Shared();
    if(Component->GetStaticMesh() && Inventory->MatchesTransform(Group.InventoryCadIds[Instance],Component->GetStaticMesh()->GetName(),Transform))
    {
        auto Bind=[&](int32 Slot,int32 Level,int32 Column)
        {if(const auto* Location=Inventory->Find(Group.InventoryCadIds[Instance],Level,Column)) Desired.Set(Slot,EffectiveInventoryState(*Location));};
        if(Group.bRack) for(const FSlot& Slot:Group.Slots) Bind(Slot.Index,Slot.Level,Slot.Column);else Bind(0,0,0);
    }
    bool bChanged=false;
    if(const auto* Code=Group.ZoneByInstance.Find(Instance))
    {
        const auto* Ids=FloorIdsByCode.Find(*Code);
        const bool bVisible=Ids && Ids->Num()==1 && FloorObservationById.FindChecked(*Ids->CreateConstIterator()).State==EGHSInventoryState::Occupied
            && Component->GetStaticMesh() && Inventory->MatchesTransform(Group.InventoryCadIds[Instance],Component->GetStaticMesh()->GetName(),Transform);
        bChanged=Group.VisibleZoneInstances.Contains(Instance)!=bVisible;
        if(bVisible) Group.VisibleZoneInstances.Add(Instance);
        else Group.VisibleZoneInstances.Remove(Instance);
    }
    for(int32 Word=0;Word<4;++Word) bChanged|=Mask.Values[Word]!=Desired.Values[Word];
    if(!bChanged) return false;
    for(int32 Slot=0;Slot<Group.SlotsPerInstance;++Slot)
    {
        if(Mask.IsKnown(Slot))
        {--BoundInventorySlots;if((uint32(Mask.Values[Slot/18])&(1u<<(Slot%18)))!=0) --OccupiedInventorySlots;else --EmptyInventorySlots;}
        if(Desired.IsKnown(Slot))
        {++BoundInventorySlots;if((uint32(Desired.Values[Slot/18])&(1u<<(Slot%18)))!=0) ++OccupiedInventorySlots;else ++EmptyInventorySlots;}
    }
    Mask=Desired;
    return WriteInstanceMask(Group,Instance,bMarkDirty);
}

bool UGHSStorageCapacityComponent::WriteInstanceMask(FGroup& Group,int32 Instance,bool bMarkDirty)
{
    auto* Component=Group.Component.Get();
    if(!Component || Component->NumCustomDataFloats<5 || Instance<0 || Instance>=Component->GetInstanceCount()) return false;
    FGHSInventoryMask Display=Group.InventoryMasks[Instance];
    if(Group.VisibleZoneInstances.Contains(Instance) && !Display.IsKnown(0)) Display.Set(0,EGHSInventoryState::Occupied);
    const uint64 Hidden=Group.ReplayHiddenSlots.FindRef(Instance);
    for(int32 Slot=0;Slot<Group.SlotsPerInstance && Hidden;++Slot)
        if(Hidden&(uint64(1)<<Slot)) Display.Set(Slot,EGHSInventoryState::Empty);
    bool bWritten=true;
    for(int32 Word=0;Word<4;++Word) bWritten&=Component->SetCustomDataValue(Instance,Word+1,Display.Values[Word],false);
    if(bMarkDirty) Component->MarkRenderStateDirty();
    return bWritten;
}

bool UGHSStorageCapacityComponent::ResolveReplaySlot(UInstancedStaticMeshComponent* Component,int32 Instance,const FString& CadId,
    int32 Level,int32 Column,const FString& LocationId,const FString& LocationCode,int32& Slot,FBox& WorldBounds) const
{
    const int32* GroupIndex=GroupByComponent.Find(Component);
    if(!GroupIndex || !Component || !Component->GetStaticMesh() || Component->NumCustomDataFloats<5) return false;
    const auto& Group=Groups[*GroupIndex];
    if(!Group.bRack || !Group.InventoryCadIds.IsValidIndex(Instance) || Group.InventoryCadIds[Instance]!=CadId) return false;
    FTransform Transform;
    if(!Component->GetInstanceTransform(Instance,Transform,true)) return false;
    const auto* Location=FGHSLocationInventory::Shared()->FindForTransform(CadId,Level,Column,Component->GetStaticMesh()->GetName(),Transform);
    if(!Location || Location->Id!=LocationId
        || !Location->Code.Equals(LocationCode,ESearchCase::CaseSensitive)) return false;
    const FSlot* Match=Group.Slots.FindByPredicate([&](const FSlot& Item){return Item.Level==Level && Item.Column==Column;});
    // Historical cargo and its timestamped position come from the recording. Live occupancy stays separate.
    if(!Match) return false;
    Slot=Match->Index;
    WorldBounds=Match->Bounds.TransformBy(Transform);
    return true;
}

bool UGHSStorageCapacityComponent::SetReplaySlotHidden(UInstancedStaticMeshComponent* Component,int32 Instance,int32 Slot,bool bHidden)
{
    const int32* GroupIndex=GroupByComponent.Find(Component);
    if(!GroupIndex) return false;
    auto& Group=Groups[*GroupIndex];
    if(!Group.bRack || !Group.InventoryMasks.IsValidIndex(Instance) || Slot<0 || Slot>=Group.SlotsPerInstance || Slot>=36) return false;
    const uint64 Bit=uint64(1)<<Slot;
    const uint64 Previous=Group.ReplayHiddenSlots.FindRef(Instance);
    const uint64 Next=bHidden?(Previous|Bit):(Previous&~Bit);
    if(Previous==Next) return true;
    if(Next) Group.ReplayHiddenSlots.Add(Instance,Next);
    else Group.ReplayHiddenSlots.Remove(Instance);
    if(WriteInstanceMask(Group,Instance)) return true;
    if(Previous) Group.ReplayHiddenSlots.Add(Instance,Previous);
    else Group.ReplayHiddenSlots.Remove(Instance);
    WriteInstanceMask(Group,Instance);
    return false;
}

void UGHSStorageCapacityComponent::SetCapacity(float Rack,float Floor)
{
    // Kept for existing Blueprint callers. Occupancy comes from individual WMS observations.
}

void UGHSStorageCapacityComponent::SetStorageVisible(bool bVisible)
{
    if(bStorageVisible==bVisible) return;
    bStorageVisible=bVisible;
    for(const FGroup& Group:Groups)
        if(auto* Component=Group.Component.Get()) Component->SetVisibility(bVisible,false);
}

bool UGHSStorageCapacityComponent::IsStorageHitVisible(UPrimitiveComponent* Component,int32 InstanceIndex,const FVector& WorldPoint) const
{
    const int32* GroupIndex=GroupByComponent.Find(Component);
    if(!GroupIndex) return true;
    if(!bStorageVisible || !Component || !Component->IsVisible() || Component->bHiddenInGame || WorldPoint.ContainsNaN()) return false;
    const FGroup& Group=Groups[*GroupIndex];
    if(InstanceIndex<0 || InstanceIndex>=Group.InstanceCount) return false;
    const auto InventoryVisible=[&](int32 Slot)
    {
        if(Group.ReplayHiddenSlots.FindRef(InstanceIndex)&(uint64(1)<<Slot)) return false;
        if(!Group.InventoryMasks.IsValidIndex(InstanceIndex) || !Group.InventoryMasks[InstanceIndex].IsKnown(Slot)) return false;
        return (uint32(Group.InventoryMasks[InstanceIndex].Values[Slot/18])&(1u<<(Slot%18)))!=0;
    };
    FTransform Transform;
    if(!Group.Component.IsValid() || !Group.Component->GetInstanceTransform(InstanceIndex,Transform,true)) return false;
    const FVector Point=Transform.InverseTransformPosition(WorldPoint);
    if(!Group.bRack)
    {
        const UStaticMesh* Mesh=Group.Component->GetStaticMesh();
        if(!Mesh || Transform.GetScale3D().GetAbsMin()<UE_SMALL_NUMBER) return false;
        const FBox Bounds=Mesh->GetBoundingBox();
        return InventoryVisible(0) || ShowsFloorZoneCargo(Component,InstanceIndex)?Bounds.IsInsideOrOn(Point):GHSLocationInventory::FloorPalletBaseBounds(Bounds).IsInsideOrOn(Point);
    }
    for(const FSlot& Slot:Group.Slots)
        if(Slot.Bounds.ExpandBy(.02).IsInsideOrOn(Point))
            return InventoryVisible(Slot.Index);
    // A point outside every cargo volume belongs to the retained steel/context.
    return true;
}

bool UGHSStorageCapacityComponent::ShowsFloorZoneCargo(UPrimitiveComponent* Component,int32 Instance) const
{
    const auto* Index=GroupByComponent.Find(Component);
    if(!Index) return false;
    const auto& Group=Groups[*Index];
    FTransform Transform;
    return Group.VisibleZoneInstances.Contains(Instance) && !Group.InventoryMasks[Instance].IsKnown(0)
        && Group.Component.IsValid() && Group.Component->GetStaticMesh() && Group.Component->GetInstanceTransform(Instance,Transform,true)
        && FGHSLocationInventory::Shared()->MatchesTransform(Group.InventoryCadIds[Instance],Group.Component->GetStaticMesh()->GetName(),Transform);
}

FString UGHSStorageCapacityComponent::GetReportJson() const
{
    const auto Report=MakeShared<FJsonObject>();
    Report->SetBoolField(TEXT("initialized"),bInitialized);
    Report->SetStringField(TEXT("error"),InitializationError);
    Report->SetBoolField(TEXT("storage_visible"),bStorageVisible);
    Report->SetNumberField(TEXT("rack_capacity"),RackCapacity);
    Report->SetNumberField(TEXT("floor_capacity"),FloorCapacity);
    Report->SetNumberField(TEXT("rack_total_slots"),RackTotalSlots);
    Report->SetNumberField(TEXT("floor_total_slots"),FloorTotalSlots);
    Report->SetNumberField(TEXT("inventory_bound_slots"),BoundInventorySlots);
    Report->SetNumberField(TEXT("inventory_empty_slots"),EmptyInventorySlots);
    Report->SetNumberField(TEXT("inventory_occupied_slots"),OccupiedInventorySlots);
    int32 VisibleRackSlots=0,VisibleFloorGroups=0;
    if(bStorageVisible) for(const FGroup& Group:Groups)
        for(int32 Instance=0;Instance<Group.InstanceCount;++Instance)
            for(int32 Slot=0;Slot<Group.SlotsPerInstance;++Slot)
            {
                const auto& Mask=Group.InventoryMasks[Instance];
                const bool bVisible=Mask.IsKnown(Slot)
                    && (uint32(Mask.Values[Slot/18])&(1u<<(Slot%18)))!=0;
                if(bVisible && !(Group.ReplayHiddenSlots.FindRef(Instance)&(uint64(1)<<Slot)))
                {if(Group.bRack) ++VisibleRackSlots;else ++VisibleFloorGroups;}
            }
    Report->SetNumberField(TEXT("rack_visible_slots"),VisibleRackSlots);
    Report->SetNumberField(TEXT("floor_visible_groups"),VisibleFloorGroups);
    int32 VisibleZonePallets=0,ObservedZones=0;
    TSet<FString> VisibleZoneCodes;
    for(const auto& Pair:FloorIdsByCode) if(Pair.Value.Num()==1) ++ObservedZones;
    if(bStorageVisible) for(const FGroup& Group:Groups)
        for(int32 Instance:Group.VisibleZoneInstances)
            if(ShowsFloorZoneCargo(Group.Component.Get(),Instance))
            {
                ++VisibleZonePallets;
                VisibleZoneCodes.Add(Group.ZoneByInstance.FindChecked(Instance));
            }
    Report->SetNumberField(TEXT("floor_zone_observed"),ObservedZones);
    Report->SetNumberField(TEXT("floor_zone_visible_groups"),VisibleZoneCodes.Num());
    Report->SetNumberField(TEXT("floor_zone_visible_pallets"),VisibleZonePallets);
    Report->SetNumberField(TEXT("floor_visible_pallets"),VisibleFloorGroups+VisibleZonePallets);
    Report->SetNumberField(TEXT("registered_components"),Groups.Num());
    Report->SetNumberField(TEXT("shared_materials"),RackMaterials.Num()+FloorMaterials.Num());
    Report->SetNumberField(TEXT("initialization_scans"),double(InitializationScans));
    Report->SetNumberField(TEXT("capacity_updates"),double(CapacityUpdates));
    Report->SetNumberField(TEXT("parameter_writes"),double(ParameterWrites));
    int32 AutoShadowGroups=0;
    for(const FGroup& Group:Groups) if(auto* Component=Group.Component.Get())
    {
        if(Component->ShadowCacheInvalidationBehavior==EShadowCacheInvalidationBehavior::Auto) ++AutoShadowGroups;
    }
    Report->SetNumberField(TEXT("shadow_cache_auto_components"),AutoShadowGroups);
    Report->SetNumberField(TEXT("shadow_cache_refreshing_components"),0);
    Report->SetNumberField(TEXT("shadow_cache_refresh_requests"),0);
    FString Result;
    FJsonSerializer::Serialize(Report,TJsonWriterFactory<>::Create(&Result));
    return Result;
}

void UGHSStorageCapacityComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    ResetForWorld();
    Super::EndPlay(EndPlayReason);
}

void UGHSStorageCapacityComponent::ResetForWorld()
{
    for(FGroup& Group:Groups) if(auto* Component=Group.Component.Get())
    {
        bool bChanged=false;
        if(Group.bRestoreAlwaysShadowInvalidation && Component->ShadowCacheInvalidationBehavior==EShadowCacheInvalidationBehavior::Auto)
        { Component->ShadowCacheInvalidationBehavior=EShadowCacheInvalidationBehavior::Always; bChanged=true; }
        if(Component->GetInstanceCount()==Group.InstanceCount)
        {
            Component->SetNumCustomDataFloats(Group.OriginalCustomDataFloats);
            for(int32 Index=0;Index<Group.InstanceCount;++Index)
                for(int32 Word=0;Word<Group.OriginalCustomDataFloats;++Word)
                {
                    const int32 Offset=Index*Group.OriginalCustomDataFloats+Word;
                    if(Group.OriginalCustomData.IsValidIndex(Offset))
                        Component->SetCustomDataValue(Index,Word,Group.OriginalCustomData[Offset],false);
                }
            bChanged=true;
        }
        if(bChanged) Component->MarkRenderStateDirty();
    }
    for(int32 Index=0;Index<SourceMaterialSlots.Num();++Index)
        if(auto* Component=SourceMaterialSlots[Index].Key.Get()) Component->SetMaterial(SourceMaterialSlots[Index].Value,SourceMaterials[Index]);
    Groups.Empty();GroupByComponent.Empty();InstancesByLocation.Empty();RackMaterials.Empty();FloorMaterials.Empty();
    FloorObservationById.Empty();FloorIdsByCode.Empty();FloorInstancesByCode.Empty();ReservedFloorCodeById.Empty();
    BoundInventorySlots=EmptyInventorySlots=OccupiedInventorySlots=0;
    SourceMaterials.Empty();SourceMaterialSlots.Empty();bInitialized=false;bStorageVisible=true;InitializationError.Empty();
}
