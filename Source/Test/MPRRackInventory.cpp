#include "MPRRackInventory.h"
#include "WarehouseLocationSnapshot.h"
#include "Async/Async.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/AssetManager.h"
#include "Engine/Level.h"
#include "Engine/StaticMesh.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Materials/MaterialInterface.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
const FSoftObjectPath CargoPath(TEXT("/Game/GHSOrderReplay/Meshes/SM_Replay_CargoRack_A1_L1_C2.SM_Replay_CargoRack_A1_L1_C2"));
const FSoftObjectPath BinMeshPath(TEXT("/Engine/BasicShapes/Cube.Cube"));
const FSoftObjectPath BinMaterialPath(TEXT("/Game/GHSZcoolSmartFactory/Materials/M_Zcool_Cargo.M_Zcool_Cargo"));
struct FSlot
{
    FString Id,Code,Area;
    FVector Center,Size;
    int32 Level=0,Column=0;
};
struct FRack
{
    FString Cad;
    FName Mesh;
    FVector Position;
    double Yaw=0;
    TArray<FSlot> Slots;
    FBox LocalBounds{ForceInit};
    FString Rows[2],Area;
    TMap<int32,FString> AreaOverrides;
    int32 First=0;
    int32 PositionDigits=2;
    bool IsBin() const { return First>0; }
};
bool ReadVector(const FJsonObject& Object,const TCHAR* Key,FVector& Out)
{
    const TArray<TSharedPtr<FJsonValue>>* Values=nullptr;
    if (!Object.TryGetArrayField(Key,Values) || Values->Num()!=3) return false;
    for (int32 Axis=0;Axis<3;++Axis)
        if (!(*Values)[Axis]->TryGetNumber(Out[Axis]) || !FMath::IsFinite(Out[Axis])) return false;
    return true;
}
}

struct FMPRRackInventory::FDefinitions
{
    TArray<FRack> Racks;
    TMultiMap<int32,int32> ByX;
    TSet<FName> Meshes;
    FVector BinSize;
    double Pitch=0;
    TArray<double> Levels;

    void AddRack(FRack&& Rack)
    {
        Meshes.Add(Rack.Mesh);
        ByX.Add(FMath::RoundToInt(Rack.Position.X),Racks.Num());
        Racks.Add(MoveTemp(Rack));
    }

    bool LoadBins(TSet<FString>& CadIds)
    {
        FString Text;
        if (!FFileHelper::LoadFileToString(Text,*(FPaths::ProjectContentDir()/TEXT("GHSTwinUI/data/mpr-bin-inventory.json")))) return false;
        TSharedPtr<FJsonObject> Root;
        const TArray<TSharedPtr<FJsonValue>> *Places=nullptr,*Heights=nullptr;
        FString Warehouse;
        int32 Schema=0;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Root) || !Root ||
            !Root->TryGetNumberField(TEXT("schemaVersion"),Schema) || Schema!=1 ||
            !Root->TryGetStringField(TEXT("warehouseId"),Warehouse) || Warehouse!=TEXT("66") ||
            !ReadVector(*Root,TEXT("binSize"),BinSize) || BinSize.GetMin()<=0 ||
            !Root->TryGetNumberField(TEXT("pitch"),Pitch) || Pitch<BinSize.X ||
            !Root->TryGetArrayField(TEXT("levels"),Heights) || Heights->Num()!=20 ||
            !Root->TryGetArrayField(TEXT("racks"),Places) || Places->IsEmpty()) return false;
        for (const auto& Value : *Heights)
        {
            double Z=0;
            if (!Value->TryGetNumber(Z) || !FMath::IsFinite(Z) || Z<BinSize.Z*.5 ||
                (!Levels.IsEmpty() && Z<Levels.Last()+BinSize.Z-.001)) return false;
            Levels.Add(Z);
        }
        const FVector Extent(4*Pitch+BinSize.X*.5,BinSize.Y,(Levels.Last()-Levels[0]+BinSize.Z)*.5);
        const FBox Bounds=FBox::BuildAABB(FVector(0,0,(Levels.Last()+Levels[0])*.5),Extent);
        for (const auto& Value : *Places)
        {
            const auto Row=Value->AsObject();
            FRack Rack;
            FString Mesh;
            const TArray<TSharedPtr<FJsonValue>>* Sides=nullptr;
            if (!Row || !Row->TryGetStringField(TEXT("cadId"),Rack.Cad) || Rack.Cad.IsEmpty() || CadIds.Contains(Rack.Cad) ||
                !Row->TryGetStringField(TEXT("mesh"),Mesh) || !Mesh.StartsWith(TEXT("SM_MPR_CADRack_")) ||
                !ReadVector(*Row,TEXT("position"),Rack.Position) || !Row->TryGetNumberField(TEXT("yaw"),Rack.Yaw) ||
                !Row->TryGetStringField(TEXT("area"),Rack.Area) || Rack.Area.IsEmpty() ||
                !Row->TryGetNumberField(TEXT("first"),Rack.First) || Rack.First<=0 ||
                (Row->HasField(TEXT("positionDigits")) &&
                 (!Row->TryGetNumberField(TEXT("positionDigits"),Rack.PositionDigits) ||
                  (Rack.PositionDigits!=2 && Rack.PositionDigits!=3))) ||
                !Row->TryGetArrayField(TEXT("rows"),Sides) || Sides->Num()!=2 ||
                !(*Sides)[0]->TryGetString(Rack.Rows[0]) || !(*Sides)[1]->TryGetString(Rack.Rows[1]) ||
                Rack.Rows[0].IsEmpty() || Rack.Rows[1].IsEmpty() || Rack.Rows[0]==Rack.Rows[1]) return false;
            CadIds.Add(Rack.Cad);
            if (Row->HasField(TEXT("areaOverrides")))
            {
                const TArray<TSharedPtr<FJsonValue>>* Overrides=nullptr;
                if (!Row->TryGetArrayField(TEXT("areaOverrides"),Overrides)) return false;
                for (const auto& Entry : *Overrides)
                {
                    auto Override=Entry->AsObject();
                    int32 Index;
                    FString Area;
                    if (!Override || !Override->TryGetNumberField(TEXT("slot"),Index) ||
                        Index<0 || Index>=2*9*Levels.Num() || Rack.AreaOverrides.Contains(Index) ||
                        !Override->TryGetStringField(TEXT("area"),Area) || Area.IsEmpty()) return false;
                    Rack.AreaOverrides.Add(Index,MoveTemp(Area));
                }
            }
            Rack.Mesh=FName(*Mesh);
            Rack.LocalBounds=Bounds;
            AddRack(MoveTemp(Rack));
        }
        return true;
    }

    void SlotGeometry(const FRack& Rack,int32 Index,FVector& Center,FVector& Size,int32& Level,int32& Column) const
    {
        if (!Rack.IsBin())
        {
            const auto& Slot=Rack.Slots[Index];
            Center=Slot.Center; Size=Slot.Size; Level=Slot.Level; Column=Slot.Column;
            return;
        }
        const int32 Side=Index/(9*Levels.Num());
        const int32 X=(Index/Levels.Num())%9;
        Level=Index%Levels.Num()+1;
        Column=X+1;
        Center=FVector((4-X)*Pitch,(Side-.5)*BinSize.Y,Levels[Level-1]);
        Size=BinSize;
    }

    TArray<FResolvedRack> Resolve(const FWarehouseLocationSnapshot& Snapshot) const
    {
        TArray<FResolvedRack> Result;
        Result.SetNum(Racks.Num());
        for (int32 R=0; R<Racks.Num(); ++R)
        {
            const FRack& Rack=Racks[R];
            auto& Match=Result[R];
            auto Add=[&](int32 SlotIndex,const FWarehouseLocationStock* Stock)
            {
                ++Match.Mapped;
                if (Stock->State!=EGHSInventoryState::Occupied) return;
                Match.Slots.Add(SlotIndex);
                Match.StockRows.Add(int32(Stock-Snapshot.Locations.GetData()));
            };
            if (Rack.IsBin())
            {
                for (int32 Side=0;Side<2;++Side)
                for (int32 X=0;X<9;++X)
                for (int32 L=0;L<Levels.Num();++L)
                {
                    const FString Code=FString::Printf(TEXT("MPR-%s-%0*d-%02d"),*Rack.Rows[Side],Rack.PositionDigits,Rack.First+X,L+1);
                    const auto* Stock=Snapshot.FindByCode(Code);
                    const int32 Index=(Side*9+X)*Levels.Num()+L;
                    const FString* Override=Rack.AreaOverrides.Find(Index);
                    if (Stock && Stock->AreaId==(Override?*Override:Rack.Area) && Snapshot.FindById(Stock->Id)==Stock)
                        Add(Index,Stock);
                }
            }
            else
            {
                for (int32 I=0;I<Rack.Slots.Num();++I)
                {
                    const auto& Slot=Rack.Slots[I];
                    const auto* Stock=Snapshot.FindById(Slot.Id);
                    if (Stock && Stock->Code==Slot.Code && Stock->AreaId==Slot.Area && Snapshot.FindByCode(Slot.Code)==Stock) Add(I,Stock);
                }
            }
        }
        return Result;
    }

    static TSharedPtr<FDefinitions> Load()
    {
        FString Text;
        if (!FFileHelper::LoadFileToString(Text,*(FPaths::ProjectContentDir()/TEXT("GHSTwinUI/data/mpr-rack-inventory.json")))) return {};
        TSharedPtr<FJsonObject> Root;
        const TArray<TSharedPtr<FJsonValue>>* Rows=nullptr;
        FString Warehouse;
        int32 Schema=0;
        if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Root) || !Root ||
            !Root->TryGetNumberField(TEXT("schemaVersion"),Schema) || Schema!=1 ||
            !Root->TryGetStringField(TEXT("warehouseId"),Warehouse) || Warehouse!=TEXT("66") ||
            !Root->TryGetArrayField(TEXT("racks"),Rows) || Rows->IsEmpty()) return {};
        auto Result=MakeShared<FDefinitions>();
        TSet<FString> Ids,Codes,CadIds;
        for (const auto& Value : *Rows)
        {
            const auto Row=Value->AsObject();
            FRack Rack;
            FString Mesh;
            const TArray<TSharedPtr<FJsonValue>>* Slots=nullptr;
            if (!Row || !Row->TryGetStringField(TEXT("cadId"),Rack.Cad) || Rack.Cad.IsEmpty() || CadIds.Contains(Rack.Cad) ||
                !Row->TryGetStringField(TEXT("mesh"),Mesh) || !Mesh.StartsWith(TEXT("SM_MPR_CADRack_")) ||
                !ReadVector(*Row,TEXT("position"),Rack.Position) || !Row->TryGetNumberField(TEXT("yaw"),Rack.Yaw) ||
                !Row->TryGetArrayField(TEXT("slots"),Slots) || Slots->IsEmpty()) return {};
            Rack.Mesh=FName(*Mesh);
            CadIds.Add(Rack.Cad);
            for (const auto& Entry : *Slots)
            {
                auto Slot=Entry->AsObject();
                FSlot Item;
                if (!Slot || !Slot->TryGetStringField(TEXT("id"),Item.Id) || Item.Id.IsEmpty() || Ids.Contains(Item.Id) ||
                    !Slot->TryGetStringField(TEXT("code"),Item.Code) || Item.Code.IsEmpty() || Codes.Contains(Item.Code) ||
                    !Slot->TryGetStringField(TEXT("area"),Item.Area) || Item.Area.IsEmpty() ||
                    !Slot->TryGetNumberField(TEXT("level"),Item.Level) || Item.Level<1 ||
                    !Slot->TryGetNumberField(TEXT("column"),Item.Column) || Item.Column<1 ||
                    !ReadVector(*Slot,TEXT("center"),Item.Center) || !ReadVector(*Slot,TEXT("size"),Item.Size) || Item.Size.GetMin()<=0) return {};
                Ids.Add(Item.Id);
                Codes.Add(Item.Code);
                Rack.LocalBounds+=FBox::BuildAABB(Item.Center,Item.Size*.5);
                Rack.Slots.Add(MoveTemp(Item));
            }
            Result->AddRack(MoveTemp(Rack));
        }
        if (!Result->LoadBins(CadIds)) return {};
        return Result;
    }
};

FMPRRackInventory::FMPRRackInventory()
{
    LoadingDefinitions=Async(EAsyncExecution::ThreadPool,&FDefinitions::Load);
    LoadingMesh=UAssetManager::GetStreamableManager().RequestAsyncLoad(TArray<FSoftObjectPath>{CargoPath,BinMeshPath,BinMaterialPath});
}
FMPRRackInventory::~FMPRRackInventory()
{
    for (auto& Rack : Placed)
        if (auto* Cargo=Rack.Cargo.Get()) Cargo->DestroyComponent();
}
void FMPRRackInventory::Queue(TSharedPtr<const FWarehouseLocationSnapshot> Snapshot,TFunction<void(bool)> Completion)
{
    check(!Pending && Snapshot && Snapshot->WarehouseId==TEXT("66") && Completion);
    if (!Definitions && !LoadingDefinitions.IsValid())
        LoadingDefinitions=Async(EAsyncExecution::ThreadPool,&FDefinitions::Load);
    if (!LoadingMesh || (LoadingMesh->HasLoadCompleted() && (!CargoPath.ResolveObject() || !BinMeshPath.ResolveObject() || !BinMaterialPath.ResolveObject())))
        LoadingMesh=UAssetManager::GetStreamableManager().RequestAsyncLoad(TArray<FSoftObjectPath>{CargoPath,BinMeshPath,BinMaterialPath});
    Pending=MoveTemp(Snapshot);
    Done=MoveTemp(Completion);
    Mapped=Occupied=0;
    ApplyFrames=0;
    MaxApplyMs=0;
    Supports.Reset();
    NextLevel=NextActor=NextComponent=NextInstance=NextRack=0;
    for (auto& Rack : Placed) Rack.Found=Rack.Ambiguous=false;
}
void FMPRRackInventory::BindInstance(UInstancedStaticMeshComponent* Support,int32 Index)
{
    FTransform Pose;
    if (!Support->GetInstanceTransform(Index,Pose,true) || !Pose.GetScale3D().Equals(FVector::OneVector,.001)) return;
    const FVector Position=Pose.GetLocation();
    const int32 X=FMath::RoundToInt(Position.X);
    for (int32 Bucket=X-1;Bucket<=X+1;++Bucket)
    for (auto It=Definitions->ByX.CreateConstKeyIterator(Bucket);It;++It)
    {
        const auto& Rack=Definitions->Racks[It.Value()];
        if (Support->GetStaticMesh()->GetFName()!=Rack.Mesh || !Position.Equals(Rack.Position,.1) ||
            !Pose.Rotator().Equals(FRotator(0,Rack.Yaw,0),.05)) continue;
        auto& Target=Placed[It.Value()];
        Target.Ambiguous|=Target.Found;
        Target.Found=true;
        Target.Support=Support;
        Target.Pose=Pose;
    }
}
void FMPRRackInventory::ApplyRack(int32 Index,UStaticMesh* Mesh,UMaterialInterface* Material)
{
    const auto& Source=Definitions->Racks[Index];
    auto& Rack=Placed[Index];
    auto* Support=Rack.Support.Get();
    auto& Occupancy=Resolved[Index];
    if (!Support || !Rack.Found || Rack.Ambiguous) Occupancy={};
    Mapped+=Occupancy.Mapped;
    Occupied+=Occupancy.Slots.Num();
    Rack.StockRows=MoveTemp(Occupancy.StockRows);
    Rack.DisplayedSnapshot=Rack.StockRows.IsEmpty()?nullptr:Pending;
    auto* Cargo=Rack.Cargo.Get();
    if (Cargo && (!Support || Cargo->GetAttachParent()!=Support))
    {
        Cargo->DestroyComponent();
        Cargo=nullptr;
    }
    const bool bUnchanged=Cargo && Occupancy.Slots==Rack.OccupiedSlots;
    Rack.OccupiedSlots=MoveTemp(Occupancy.Slots);
    if (bUnchanged) return;
    if (Rack.OccupiedSlots.IsEmpty())
    {
        if (Cargo) Cargo->ClearInstances();
        return;
    }
    if (!Cargo)
    {
        AActor* Owner=Support->GetOwner();
        Cargo=NewObject<UInstancedStaticMeshComponent>(Owner,NAME_None,RF_Transient);
        Cargo->SetupAttachment(Support);
        Cargo->SetMobility(EComponentMobility::Movable);
        Cargo->ComponentTags.Add(TEXT("MPRInventoryRackCargo"));
        Cargo->ComponentTags.Add(FName(*Source.Cad));
        Cargo->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Cargo->SetCanEverAffectNavigation(false);
        Cargo->SetGenerateOverlapEvents(false);
        Cargo->SetStaticMesh(Mesh);
        if (Material) Cargo->SetMaterial(0,Material);
        Cargo->SetVisibility(bVisible);
        Owner->AddInstanceComponent(Cargo);
        Cargo->RegisterComponent();
        Rack.Cargo=Cargo;
    }
    else Cargo->ClearInstances();
    const auto Bounds=Mesh->GetBoundingBox();
    TArray<FTransform> Transforms;
    Transforms.Reserve(Rack.OccupiedSlots.Num());
    for (int32 I : Rack.OccupiedSlots)
    {
        FVector Center,Size;
        int32 Level,Column;
        Definitions->SlotGeometry(Source,I,Center,Size,Level,Column);
        const FVector Scale=Size/Bounds.GetSize();
        const FTransform Local(FQuat::Identity,Center-Bounds.GetCenter()*Scale,Scale);
        Transforms.Add(Local*Rack.Pose);
    }
    Cargo->AddInstances(Transforms,false,true,false);
}
void FMPRRackInventory::Tick(UWorld* World)
{
    if (!Pending || !World) return;
    if (LoadingDefinitions.IsValid())
    {
        if (!LoadingDefinitions.IsReady()) return;
        Definitions=LoadingDefinitions.Consume();
        if (Definitions) Placed.SetNum(Definitions->Racks.Num());
    }
    if (LoadingMesh && !LoadingMesh->HasLoadCompleted()) return;
    auto* Mesh=Cast<UStaticMesh>(CargoPath.ResolveObject());
    auto* Bin=Cast<UStaticMesh>(BinMeshPath.ResolveObject());
    auto* Material=Cast<UMaterialInterface>(BinMaterialPath.ResolveObject());
    if (!Definitions || !Mesh || !Bin || !Material || Mesh->GetBoundingBox().GetSize().GetMin()<=0)
    {
        UE_LOG(LogTemp,Error,TEXT("MPR_RACK_INVENTORY missing or invalid binding file or cargo asset"));
        Pending.Reset();
        auto Complete=MoveTemp(Done); Complete(false);
        return;
    }
    if (Resolved.IsEmpty() && !Resolving.IsValid())
        Resolving=Async(EAsyncExecution::ThreadPool,[Map=Definitions,Snapshot=Pending] { return Map->Resolve(*Snapshot); });
    const double Deadline=FPlatformTime::Seconds()+.001;
    const auto& Levels=World->GetLevels();
    while (NextLevel<Levels.Num() && FPlatformTime::Seconds()<Deadline)
    {
        auto* Level=Levels[NextLevel];
        if (!Level || NextActor>=Level->Actors.Num()) { ++NextLevel;NextActor=0;continue; }
        AActor* Actor=Level->Actors[NextActor++];
        if (!IsValid(Actor)) continue;
        TInlineComponentArray<UInstancedStaticMeshComponent*> Components(Actor);
        for (auto* C : Components)
            if (C->GetStaticMesh() && Definitions->Meshes.Contains(C->GetStaticMesh()->GetFName())) Supports.Add(C);
    }
    while (NextComponent<Supports.Num() && FPlatformTime::Seconds()<Deadline)
    {
        auto* Support=Supports[NextComponent].Get();
        if (!Support || NextInstance>=Support->GetInstanceCount()) { ++NextComponent;NextInstance=0;continue; }
        BindInstance(Support,NextInstance++);
    }
    if (NextLevel<Levels.Num() || NextComponent<Supports.Num()) return;
    if (Resolving.IsValid())
    {
        if (!Resolving.IsReady()) return;
        Resolved=Resolving.Consume();
    }
    const double ApplyStart=FPlatformTime::Seconds();
    while (NextRack<Placed.Num() && FPlatformTime::Seconds()<Deadline)
    {
        const bool IsBin=Definitions->Racks[NextRack].IsBin();
        ApplyRack(NextRack++,IsBin?Bin:Mesh,IsBin?Material:nullptr);
    }
    ++ApplyFrames;
    MaxApplyMs=FMath::Max(MaxApplyMs,(FPlatformTime::Seconds()-ApplyStart)*1000);
    if (NextRack==Placed.Num())
    {
        const bool bFoundRack=Placed.ContainsByPredicate([](const FPlacedRack& Rack) { return Rack.Found && !Rack.Ambiguous; });
        UE_LOG(LogTemp,Display,TEXT("MPR_RACK_INVENTORY mapped=%d occupied=%d applyFrames=%d maxApplyMs=%.2f"),Mapped,Occupied,ApplyFrames,MaxApplyMs);
        if (!bFoundRack) UE_LOG(LogTemp,Warning,TEXT("MPR_RACK_INVENTORY could not locate any verified CAD rack"));
        Resolved.Reset();
        Pending.Reset();
        auto Complete=MoveTemp(Done); Complete(bFoundRack);
    }
}
void FMPRRackInventory::SetVisible(bool Visible)
{
    bVisible=Visible;
    for (auto& Rack : Placed)
        if (auto* Cargo=Rack.Cargo.Get()) Cargo->SetVisibility(Visible);
}
TSharedPtr<FJsonObject> FMPRRackInventory::Pick(const FVector& Origin,const FVector& Direction) const
{
    if (!bVisible || !Definitions) return {};
    double Closest=TNumericLimits<double>::Max();
    const FRack* SelectedRack=nullptr;
    const FWarehouseLocationStock* SelectedStock=nullptr;
    int32 SelectedLevel=0,SelectedColumn=0;
    for (int32 R=0;R<Placed.Num();++R)
    {
        const auto& Rack=Placed[R];
        auto* Cargo=Rack.Cargo.Get();
        if (!Cargo || !Cargo->IsVisible() || Cargo->GetOwner()->IsHidden()) continue;
        const auto LocalOrigin=Rack.Pose.InverseTransformPosition(Origin);
        const auto LocalRay=Rack.Pose.InverseTransformVector(Direction)*200000;
        const auto LocalEnd=LocalOrigin+LocalRay;
        if (!FMath::LineBoxIntersection(Definitions->Racks[R].LocalBounds,LocalOrigin,LocalEnd,LocalRay)) continue;
        for (int32 S=0; S<Rack.OccupiedSlots.Num(); ++S)
        {
            FVector Center,Size;
            int32 Level,Column;
            Definitions->SlotGeometry(Definitions->Racks[R],Rack.OccupiedSlots[S],Center,Size,Level,Column);
            const auto Box=FBox::BuildAABB(Center,Size*.5);
            FVector Hit,Normal;
            float Time=0;
            if (!FMath::LineExtentBoxIntersection(Box,LocalOrigin,LocalEnd,FVector::ZeroVector,Hit,Normal,Time) || Time>=Closest) continue;
            Closest=Time;
            SelectedRack=&Definitions->Racks[R];
            SelectedStock=&Rack.DisplayedSnapshot->Locations[Rack.StockRows[S]];
            SelectedLevel=Level;
            SelectedColumn=Column;
        }
    }
    if (!SelectedStock) return {};
    auto Inventory=MakeShared<FJsonObject>();
    Inventory->SetStringField(TEXT("warehouseId"),TEXT("66"));
    Inventory->SetStringField(TEXT("mappingStatus"),TEXT("mapped"));
    Inventory->SetStringField(TEXT("locationId"),SelectedStock->Id);
    Inventory->SetStringField(TEXT("locationCode"),SelectedStock->Code);
    auto Selection=MakeShared<FJsonObject>();
    Selection->SetStringField(TEXT("kind"),TEXT("material"));
    Selection->SetStringField(TEXT("id"),TEXT("MPR-LOCATION:")+SelectedStock->Id);
    Selection->SetStringField(TEXT("cadId"),SelectedRack->Cad);
    Selection->SetStringField(TEXT("title"),SelectedStock->Code);
    Selection->SetNumberField(TEXT("level"),SelectedLevel);
    Selection->SetNumberField(TEXT("column"),SelectedColumn);
    Selection->SetObjectField(TEXT("inventory"),Inventory);
    return Selection;
}
