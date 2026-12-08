#include "GHSStorageCapacityComponent.h"
#include "WarehouseLocationSnapshot.h"
#include "WarehouseInventoryFrameSlice.h"
#include "Async/Async.h"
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
#include <numeric>

// Immutable CAD identity and instance indices. Worker threads never access a world or a component.
struct FGHSSceneStockBindings
{
    struct FEntry
    {
        const FString *Code=nullptr,*Id=nullptr;
        FIntPoint Instance;
        bool IsZone() const { return Instance.X==INDEX_NONE; }
    };
    TArray<FEntry> Entries;
    // Keep the immutable strings backing Entries alive through world changes.
    TSharedRef<FGHSLocationInventory> Catalog=FGHSLocationInventory::Shared();
    TSet<FString> ReservedFloorIds;
};

struct FGHSSceneStockDelta
{
    TSharedRef<TArray<EGHSInventoryState>> States=MakeShared<TArray<EGHSInventoryState>>();
    TArray<int32> Changes;
    int32 MappedCount=0;
    int32 ApplyFrames=0,ChangedInstances=0;
    double MaxSliceMs=0.;
};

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
    PrimaryComponentTick.bCanEverTick=true;
    PrimaryComponentTick.bStartWithTickEnabled=false;
    PrimaryComponentTick.bTickEvenWhenPaused=true;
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
            for(int32 Slot=0;Slot<Component->GetNumMaterials();++Slot)
            {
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
    if(bInitialized)
    {
        InstallRackJoints(CadGroups);
        BuildSnapshotBindings();
    }
    if(!bInitialized && InitializationError.IsEmpty()) InitializationError=TEXT("No prepared storage components found in this world");
    return bInitialized;
}

void UGHSStorageCapacityComponent::BuildSnapshotBindings()
{
    auto Bindings=MakeShared<FGHSSceneStockBindings>();
    Bindings->Entries.Reserve(InstancesByLocation.Num()+FloorInstancesByCode.Num());
    for(const auto& Pair:InstancesByLocation)
    {
        const FBoundInstance& Target=Pair.Value;
        if(Target.Location) Bindings->Entries.Add({&Target.Location->Code,&Target.Location->Id,Target.GroupAndInstance});
    }
    const auto& Zones=Bindings->Catalog->GetFloorZones();
    for(const auto& Zone:Zones)
        if(!Zone.Value.LocationId.IsEmpty()) Bindings->ReservedFloorIds.Add(Zone.Value.LocationId);
    for(const auto& Pair:FloorInstancesByCode)
    {
        const auto& Zone=Zones.FindChecked(Pair.Key);
        Bindings->Entries.Add({&Zone.Code,&Zone.LocationId,{INDEX_NONE,INDEX_NONE}});
    }
    SnapshotBindings=Bindings;
}

bool UGHSStorageCapacityComponent::QueueInventorySnapshot(TSharedPtr<const FWarehouseLocationSnapshot> Snapshot,TFunction<void(int32)> OnApplied)
{
    check(IsInGameThread());
    FDateTime ReadAt;
    if(!Snapshot || !SnapshotBindings || SnapshotDiff.IsValid() || PendingSnapshotDelta || Snapshot->WarehouseId!=TEXT("108")
        || !FDateTime::ParseIso8601(*Snapshot->SourceReadAtUtc,ReadAt) || ReadAt<LatestSnapshotRead) return false;
    LatestSnapshotRead=ReadAt;
    SnapshotCompletion=MoveTemp(OnApplied);
    SnapshotDiff=Async(EAsyncExecution::ThreadPool,[Bindings=SnapshotBindings,
        Previous=AppliedSnapshotStates,Snapshot=MoveTemp(Snapshot)]()
    {
        auto Delta=MakeShared<FGHSSceneStockDelta>();
        Delta->States->Reserve(Bindings->Entries.Num());
        for(int32 Index=0;Index<Bindings->Entries.Num();++Index)
        {
            const auto& Entry=Bindings->Entries[Index];
            const bool bCodeOnly=Entry.Id->IsEmpty();
            const auto* Stock=bCodeOnly ? Snapshot->FindByCode(*Entry.Code) : Snapshot->FindById(*Entry.Id);
            const bool bMapped=Stock && Stock->Code.Equals(*Entry.Code,ESearchCase::CaseSensitive)
                && (!Entry.IsZone() || Stock->AreaId==TEXT("513"))
                && (!bCodeOnly || !Bindings->ReservedFloorIds.Contains(Stock->Id));
            const auto State=bMapped ? Stock->State : EGHSInventoryState::Unknown;
            Delta->MappedCount+=bMapped;
            Delta->States->Add(State);
            const auto OldState=Previous ? (*Previous)[Index] : EGHSInventoryState::Unknown;
            if(OldState!=State) Delta->Changes.Add(Index);
        }
        // Apply adjacent slot changes together so the same rack mask is written once per batch.
        Delta->Changes.Sort([&](int32 Left,int32 Right)
        {
            const FIntPoint A=Bindings->Entries[Left].Instance,B=Bindings->Entries[Right].Instance;
            if(A.X!=B.X) return A.X<B.X;
            if(A.Y!=B.Y) return A.Y<B.Y;
            return Left<Right;
        });
        return Delta;
    });
    SetComponentTickEnabled(true);
    return true;
}

void UGHSStorageCapacityComponent::TickComponent(float DeltaTime,ELevelTick TickType,FActorComponentTickFunction* ThisTickFunction)
{
    Super::TickComponent(DeltaTime,TickType,ThisTickFunction);
    if(SnapshotDiff.IsReady()) PendingSnapshotDelta=SnapshotDiff.Consume();
    if(!PendingSnapshotDelta) return;
    const double Started=FPlatformTime::Seconds();
    const double Deadline=WarehouseInventoryFrameSlice::Deadline(1.5);
    const int32 MaxOperations=WarehouseInventoryFrameSlice::ScaledCount(192);
    FIntPoint DirtyInstance(INDEX_NONE,INDEX_NONE);
    auto Flush=[&]()
    {
        if(DirtyInstance.X==INDEX_NONE) return;
        FGroup& Group=Groups[DirtyInstance.X];
        auto* Component=Group.Component.Get();
        FTransform Transform;
        if(Component && Component->GetInstanceTransform(DirtyInstance.Y,Transform,true)
            && RefreshInventoryMask(Group,DirtyInstance.Y,Transform,false)) ++PendingSnapshotDelta->ChangedInstances;
        DirtyInstance={INDEX_NONE,INDEX_NONE};
    };
    auto Schedule=[&](FIntPoint Instance)
    {
        if(DirtyInstance!=Instance) Flush();
        DirtyInstance=Instance;
    };
    auto& Delta=*PendingSnapshotDelta;
    for(int32 Work=0;NextSnapshotChange<Delta.Changes.Num() && Work<MaxOperations && (Work==0 || FPlatformTime::Seconds()<Deadline);++Work)
    {
        const int32 Index=Delta.Changes[NextSnapshotChange];
        const auto& Binding=SnapshotBindings->Entries[Index];
        const auto State=(*Delta.States)[Index];
        if(Binding.IsZone())
        {
            const auto& Pallets=FloorInstancesByCode.FindChecked(*Binding.Code);
            if(NextZonePallet==0)
            {
                const bool bWasOccupied=SnapshotZoneStates.FindRef(*Binding.Code)==EGHSInventoryState::Occupied;
                SnapshotZoneStates.Add(*Binding.Code,State);
                if(bWasOccupied==(State==EGHSInventoryState::Occupied)) { ++NextSnapshotChange; continue; }
            }
            Schedule(Pallets[NextZonePallet++]);
            if(NextZonePallet<Pallets.Num()) continue;
            NextZonePallet=0;
        }
        else
        {
            FBoundInstance& Target=InstancesByLocation.FindChecked(*Binding.Id);
            if(Target.State!=State)
            {
                Target.State=State;
                Schedule(Binding.Instance);
            }
        }
        ++NextSnapshotChange;
    }
    // The UE 5.8 instance-data manager batches SetCustomDataValue changes per component.
    Flush();
    ++Delta.ApplyFrames;
    Delta.MaxSliceMs=FMath::Max(Delta.MaxSliceMs,(FPlatformTime::Seconds()-Started)*1000.);
    if(NextSnapshotChange<Delta.Changes.Num()) return;
    const int32 MappedCount=Delta.MappedCount;
    UE_LOG(LogTemp,Display,TEXT("GHS_SCENE_SNAPSHOT_APPLIED mapped=%d changed_bindings=%d changed_instances=%d apply_frames=%d max_slice_ms=%.3f"),
        MappedCount,Delta.Changes.Num(),Delta.ChangedInstances,Delta.ApplyFrames,Delta.MaxSliceMs);
    AppliedSnapshotStates=Delta.States;
    PendingSnapshotDelta.Reset();
    NextSnapshotChange=0;
    SetComponentTickEnabled(false);
    auto Completion=MoveTemp(SnapshotCompletion);
    if(Completion) Completion(MappedCount);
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
        const bool bVisible=SnapshotZoneStates.FindRef(*Code)==EGHSInventoryState::Occupied && Component->GetStaticMesh()
            && Inventory->MatchesTransform(Group.InventoryCadIds[Instance],Component->GetStaticMesh()->GetName(),Transform);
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
    for(UInstancedStaticMeshComponent* Joint : RackJointComponents) Joint->SetVisibility(bVisible,false);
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
    for(const auto& Pair:SnapshotZoneStates) if(Pair.Value!=EGHSInventoryState::Unknown) ++ObservedZones;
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
    int32 JointInstances = 0;
    for (UInstancedStaticMeshComponent* Joint : RackJointComponents) JointInstances += Joint->GetInstanceCount();
    Report->SetNumberField(TEXT("rack_joint_instances"),JointInstances);
    Report->SetNumberField(TEXT("jointed_rack_groups"),OriginalRackMeshes.Num());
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
    SnapshotDiff.Reset();
    SetComponentTickEnabled(false);
    SnapshotBindings.Reset();AppliedSnapshotStates.Reset();PendingSnapshotDelta.Reset();
    SnapshotCompletion=nullptr;LatestSnapshotRead=FDateTime();
    SnapshotZoneStates.Empty();NextSnapshotChange=0;NextZonePallet=0;
    RemoveRackJoints();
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
    FloorInstancesByCode.Empty();
    BoundInventorySlots=EmptyInventorySlots=OccupiedInventorySlots=0;
    SourceMaterials.Empty();SourceMaterialSlots.Empty();bInitialized=false;bStorageVisible=true;InitializationError.Empty();
}
