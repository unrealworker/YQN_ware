#include "MPRRackInventory.h"
#include "GHSTwinSceneData.h"
#include "WarehouseLocationSnapshot.h"
#include "WarehouseInventoryFrameSlice.h"
#include "Async/Async.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/AssetManager.h"
#include "Engine/Level.h"
#include "Engine/StaticMesh.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
const FSoftObjectPath BinMeshPath(TEXT("/Game/MPRWarehouse/Inventory/SM_MPR_F20_Carton.SM_MPR_F20_Carton"));
constexpr int32 BinColumns=9;
constexpr double NearDetailDistance=2000.;
constexpr double FarDetailDistance=3000.;
TAutoConsoleVariable<int32> F20RunBatches(TEXT("warehouse.MPR.F20RunBatches"),1,
    TEXT("Batch consecutive occupied MPR F20 cartons in the distant perspective view (0=off, 1=on)."));

FIntVector RunTile(const FVector& Position,int32 Length)
{
    constexpr double TileSize=2400.;
    return FIntVector(FMath::FloorToInt(Position.X/TileSize),FMath::FloorToInt(Position.Y/TileSize),Length);
}

enum class ECargoGeometry { Pallet, Carton, CartonRun };

UInstancedStaticMeshComponent* CreateCargo(UInstancedStaticMeshComponent* Support,UStaticMesh* Mesh,
    FName Tag,ECargoGeometry Geometry,bool bVisible)
{
    AActor* Owner=Support->GetOwner();
    auto* Cargo=NewObject<UInstancedStaticMeshComponent>(Owner,NAME_None,RF_Transient);
    Cargo->SetupAttachment(Support);
    Cargo->SetMobility(EComponentMobility::Movable);
    Cargo->ComponentTags.Add(TEXT("MPRInventoryRackCargo"));
    Cargo->ComponentTags.Add(Tag);
    Cargo->SetCollisionEnabled(ECollisionEnabled::NoCollision);
    Cargo->SetCanEverAffectNavigation(false);
    Cargo->SetGenerateOverlapEvents(false);
    Cargo->SetStaticMesh(Mesh);
    if (Geometry!=ECargoGeometry::Pallet) Cargo->SetCastShadow(false);
    if (Geometry==ECargoGeometry::CartonRun)
    {
        // One distant run can span a whole bay. Tracking its surface in Lumen
        // while zooming costs more than tracing the original small cartons.
        Cargo->SetAffectDynamicIndirectLighting(false);
        Cargo->SetAffectDistanceFieldLighting(false);
        Cargo->SetVisibleInRayTracing(false);
    }
    Cargo->SetVisibility(bVisible);
    Owner->AddInstanceComponent(Cargo);
    Cargo->RegisterComponent();
    return Cargo;
}
struct FSlot
{
    FString Id,Code,Area;
    FVector Center,Size;
    int32 Level=0,Column=0,MeshIndex=INDEX_NONE,PlanColumn=INDEX_NONE;
};
struct FRack
{
    FString Cad;
    FName Mesh;
    FVector Position;
    double Yaw=0;
    TArray<FSlot> Slots;
    FBox LocalBounds{ForceInit};
    FBox PlanBounds{ForceInit};
    TArray<double> TopBases;
    FString Rows[2],Area;
    TMap<int32,FString> AreaOverrides;
    int32 First=0;
    int32 PositionDigits=2;
    bool IsBin() const { return First>0; }
    int32 CargoMeshIndex(int32 Slot) const { return IsBin()?0:Slots[Slot].MeshIndex; }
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
    FBox BinWorldBounds{ForceInit};
    double Pitch=0;
    TArray<double> Levels;
    TArray<FSoftObjectPath> CargoPaths{BinMeshPath};
    int32 FirstRunMesh=INDEX_NONE;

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
            Rack.PlanBounds=Bounds;
            BinWorldBounds+=Bounds.TransformBy(FTransform(FRotator(0,Rack.Yaw,0),Rack.Position));
            AddRack(MoveTemp(Rack));
        }
        return true;
    }

    void SlotGeometry(const FRack& Rack,int32 Index,FVector& Center,FVector& Size,int32& Level,int32& Column,bool bProject=false) const
    {
        if (!Rack.IsBin())
        {
            const auto& Slot=Rack.Slots[Index];
            Center=Slot.Center; Size=Slot.Size; Level=Slot.Level; Column=Slot.Column;
            if (bProject) Center.Z=Rack.TopBases[Slot.PlanColumn]+Size.Z*.5;
            return;
        }
        const int32 Side=Index/(9*Levels.Num());
        const int32 X=(Index/Levels.Num())%9;
        Level=Index%Levels.Num()+1;
        Column=X+1;
        Center=FVector((4-X)*Pitch,(Side-.5)*BinSize.Y,bProject?Levels.Last():Levels[Level-1]);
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
            Match.StockRows.Init(INDEX_NONE,Rack.IsBin()?2*9*Levels.Num():Rack.Slots.Num());
            // Keep a single WMS identity per physical XY column. Occupied rows
            // win over empty ones even when a higher layer is empty.
            TArray<int32,TInlineAllocator<18>> Top;
            Top.Init(INDEX_NONE,Rack.IsBin()?18:Rack.TopBases.Num());
            auto Add=[&](int32 SlotIndex,const FWarehouseLocationStock* Stock)
            {
                ++Match.Mapped;
                Match.StockRows[SlotIndex]=int32(Stock-Snapshot.Locations.GetData());
                const bool bOccupied=Stock->State==EGHSInventoryState::Occupied;
                if (bOccupied) Match.Slots.Add(SlotIndex);
                int32& Current=Top[Rack.IsBin()?SlotIndex/Levels.Num():Rack.Slots[SlotIndex].PlanColumn];
                if (Current==INDEX_NONE) { Current=SlotIndex; return; }
                const bool bCurrentOccupied=Snapshot.Locations[Match.StockRows[Current]].State==EGHSInventoryState::Occupied;
                const bool bHigher=Rack.IsBin()?SlotIndex>Current:Rack.Slots[SlotIndex].Center.Z>Rack.Slots[Current].Center.Z;
                if (bOccupied!=bCurrentOccupied ? bOccupied : bHigher) Current=SlotIndex;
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
                // Consecutive columns on the same level and side form one render
                // instance. Build these once on the snapshot worker.
                TBitArray<TInlineAllocator<12>> OccupiedSlots(false,Match.StockRows.Num());
                for (int32 Slot : Match.Slots) OccupiedSlots[Slot]=true;
                for (int32 Side=0;Side<2;++Side)
                for (int32 Level=0;Level<Levels.Num();++Level)
                {
                    for (int32 Column=0;Column<BinColumns;)
                    {
                        const int32 FirstSlot=(Side*BinColumns+Column)*Levels.Num()+Level;
                        if (!OccupiedSlots[FirstSlot]) { ++Column; continue; }
                        int32 Length=1;
                        while (Column+Length<BinColumns && OccupiedSlots[FirstSlot+Length*Levels.Num()]) ++Length;
                        Match.CartonRuns.Add({uint16(FirstSlot),uint8(Length)});
                        Column+=Length;
                    }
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
            for (int32 Index : Top)
            {
                if (Index==INDEX_NONE) continue;
                Match.PlanPickSlots.Add(Index);
                if (Snapshot.Locations[Match.StockRows[Index]].State==EGHSInventoryState::Occupied)
                    Match.PlanSlots.Add(Index);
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
        TMap<int32,int32> MeshByHeight;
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
            TMap<FIntPoint,int32> PhysicalColumns;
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
                const int32 HeightKey=FMath::RoundToInt(Item.Size.Z*10000);
                int32& MeshIndex=MeshByHeight.FindOrAdd(HeightKey,INDEX_NONE);
                if (MeshIndex==INDEX_NONE)
                {
                    const FString Name=FString::Printf(TEXT("SM_MPR_RackLoad_H%d"),HeightKey);
                    MeshIndex=Result->CargoPaths.Emplace(TEXT("/Game/MPRWarehouse/Inventory/")+Name+TEXT(".")+Name);
                }
                Item.MeshIndex=MeshIndex;
                const FIntPoint XY(FMath::RoundToInt(Item.Center.X*100.),FMath::RoundToInt(Item.Center.Y*100.));
                int32& PlanColumn=PhysicalColumns.FindOrAdd(XY,INDEX_NONE);
                const double Base=Item.Center.Z-Item.Size.Z*.5;
                if (PlanColumn==INDEX_NONE) PlanColumn=Rack.TopBases.Add(Base);
                else Rack.TopBases[PlanColumn]=FMath::Max(Rack.TopBases[PlanColumn],Base);
                Item.PlanColumn=PlanColumn;
                Rack.LocalBounds+=FBox::BuildAABB(Item.Center,Item.Size*.5);
                Rack.Slots.Add(MoveTemp(Item));
            }
            for (const FSlot& Slot : Rack.Slots)
            {
                FVector Center=Slot.Center;
                Center.Z=Rack.TopBases[Slot.PlanColumn]+Slot.Size.Z*.5;
                Rack.PlanBounds+=FBox::BuildAABB(Center,Slot.Size*.5);
            }
            Result->AddRack(MoveTemp(Rack));
        }
        if (!Result->LoadBins(CadIds)) return {};
        Result->FirstRunMesh=Result->CargoPaths.Num();
        for (int32 Length=1;Length<=BinColumns;++Length)
        {
            const FString Name=FString::Printf(TEXT("SM_MPR_F20_Run_%d"),Length);
            Result->CargoPaths.Emplace(TEXT("/Game/MPRWarehouse/Inventory/Runs/")+Name+TEXT(".")+Name);
        }
        return Result;
    }
};

FMPRRackInventory::FMPRRackInventory()
{
    LoadingDefinitions=Async(EAsyncExecution::ThreadPool,&FDefinitions::Load);
}
FMPRRackInventory::~FMPRRackInventory()
{
    for (auto& Rack : Placed)
        for (auto& Pair : Rack.CargoByMesh)
            if (auto* Cargo=Pair.Value.Get()) Cargo->DestroyComponent();
    for (auto& Pair : RunPool)
        if (auto* Cargo=Pair.Value.Get()) Cargo->DestroyComponent();
}
void FMPRRackInventory::Queue(TSharedPtr<const FWarehouseLocationSnapshot> Snapshot,TFunction<void(bool)> Completion)
{
    check(!Pending && Snapshot && Snapshot->WarehouseId==TEXT("66") && Completion);
    if (!Definitions && !LoadingDefinitions.IsValid())
        LoadingDefinitions=Async(EAsyncExecution::ThreadPool,&FDefinitions::Load);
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
void FMPRRackInventory::ApplyRack(int32 Index)
{
    auto& Rack=Placed[Index];
    auto* Support=Rack.Support.Get();
    auto& Occupancy=Resolved[Index];
    if (!Support || !Rack.Found || Rack.Ambiguous) Occupancy={};
    Mapped+=Occupancy.Mapped;
    Occupied+=Occupancy.Slots.Num();
    Rack.DisplayedSnapshot=Occupancy.Mapped>0?Pending:nullptr;
    const bool bStockChanged=Rack.Stock.VisibleSlots(bPlanView)!=Occupancy.VisibleSlots(bPlanView);
    Rack.Stock=MoveTemp(Occupancy);
    UpdateCargo(Index,bStockChanged);
}

void FMPRRackInventory::ClearRuns(int32 Index)
{
    auto& Rack=Placed[Index];
    for (auto& Pair : Rack.RunsByLength)
    {
        auto* Cargo=Pair.Value.Component.Get();
        if (!Cargo) continue;
        Cargo->RemoveInstancesById(Pair.Value.Ids,false);
        if (Cargo->GetInstanceCount()==0)
        {
            auto* Parent=Cast<UInstancedStaticMeshComponent>(Cargo->GetAttachParent());
            RunPool.Remove(FRunPoolKey(Parent,RunTile(Definitions->Racks[Index].Position,Pair.Key)));
            Cargo->DestroyComponent();
        }
    }
    Rack.RunsByLength.Reset();
}

void FMPRRackInventory::AddRuns(int32 Index,UInstancedStaticMeshComponent* Support)
{
    auto& Rack=Placed[Index];
    const auto& Source=Definitions->Racks[Index];
    TArray<FTransform> Batches[BinColumns];
    const FQuat OppositeAisle(FVector::UpVector,UE_PI);
    for (const FCartonRun& Run : Rack.Stock.CartonRuns)
    {
        FVector Center,Size;
        int32 Level,Column;
        Definitions->SlotGeometry(Source,Run.FirstSlot,Center,Size,Level,Column);
        Center.X-=(Run.Length-1)*Definitions->Pitch*.5;
        const FQuat Rotation=Center.Y>0?OppositeAisle:FQuat::Identity;
        Batches[Run.Length-1].Add(FTransform(Rotation,Center)*Rack.Pose);
    }
    for (int32 Length=1;Length<=BinColumns;++Length)
    {
        const auto& Batch=Batches[Length-1];
        if (Batch.IsEmpty()) continue;
        const FRunPoolKey Key(Support,RunTile(Source.Position,Length));
        auto& Entry=RunPool.FindOrAdd(Key);
        auto* Cargo=Entry.Get();
        if (!Cargo)
        {
            Cargo=CreateCargo(Support,LoadedMeshes[Definitions->FirstRunMesh+Length-1],TEXT("MPRF20RunBatch"),ECargoGeometry::CartonRun,bVisible);
            Cargo->SetRemoveSwap();
            Entry=Cargo;
        }
        auto& Draw=Rack.RunsByLength.Add(Length);
        Draw.Component=Cargo;
        Draw.Ids=Cargo->AddInstancesById(Batch,true,false);
    }
}

void FMPRRackInventory::UpdateCargo(int32 Index,bool bStockChanged)
{
    auto& Rack=Placed[Index];
    auto* Support=Rack.Support.Get();
    const auto& Source=Definitions->Racks[Index];
    const bool bRuns=Source.IsBin() && ViewOrigin.IsSet() && !bPlanView && !Rack.Stock.Slots.IsEmpty() &&
        (bAllBinsDistant || Source.LocalBounds.ComputeSquaredDistanceToPoint(Rack.Pose.InverseTransformPosition(*ViewOrigin))>
            FMath::Square(Rack.bShowingRuns?NearDetailDistance:FarDetailDistance));
    bool bNeedsRebuild=bStockChanged || Rack.bShowingPlan!=bPlanView ||
        Rack.bShowingRuns!=bRuns || Rack.RenderedSupport.Get()!=Support;
    if (!bNeedsRebuild && Rack.bShowingRuns)
    {
        for (const auto& Pair : Rack.RunsByLength)
            if (!Pair.Value.Component.IsValid() || Pair.Value.Component->GetAttachParent()!=Support)
            { bNeedsRebuild=true; break; }
    }
    for (auto It=Rack.CargoByMesh.CreateIterator();It;++It)
    {
        auto* Cargo=It.Value().Get();
        if (Cargo && Support && Cargo->GetAttachParent()==Support) continue;
        if (Cargo) Cargo->DestroyComponent();
        It.RemoveCurrent();
        bNeedsRebuild=true;
    }
    if (!bNeedsRebuild) return;
    Rack.RenderedSupport=Support;
    Rack.bShowingPlan=bPlanView;
    Rack.bShowingRuns=bRuns;
    ClearRuns(Index);
    for (const auto& Pair : Rack.CargoByMesh)
        if (Pair.Value->GetInstanceCount()>0) Pair.Value->ClearInstances();
    const auto& Target=Rack.Stock.VisibleSlots(bPlanView);
    if (!Support || Target.IsEmpty()) return;
    if (bRuns)
    {
        AddRuns(Index,Support);
        return;
    }
    TArray<TArray<FTransform>,TInlineAllocator<6>> Batches;
    Batches.SetNum(Definitions->FirstRunMesh);
    if (Source.IsBin()) Batches[0].Reserve(Target.Num());
    const FQuat OppositeAisle(FVector::UpVector, UE_PI);
    for (int32 I : Target)
    {
        FVector Center,Size;
        int32 Level,Column;
        Definitions->SlotGeometry(Source,I,Center,Size,Level,Column,Rack.bShowingPlan);
        const FQuat Rotation = Source.IsBin() && Center.Y > 0 ? OppositeAisle : FQuat::Identity;
        Batches[Source.CargoMeshIndex(I)].Add(FTransform(Rotation,Center)*Rack.Pose);
    }
    for (int32 MeshIndex=0;MeshIndex<Batches.Num();++MeshIndex)
    {
        if (Batches[MeshIndex].IsEmpty()) continue;
        auto& Component=Rack.CargoByMesh.FindOrAdd(MeshIndex);
        auto* Cargo=Component.Get();
        if (!Cargo)
        {
            const auto Geometry=Source.IsBin()?ECargoGeometry::Carton:ECargoGeometry::Pallet;
            Cargo=CreateCargo(Support,LoadedMeshes[MeshIndex],FName(*Source.Cad),Geometry,bVisible);
            Component=Cargo;
        }
        Cargo->AddInstances(Batches[MeshIndex],false,true,false);
    }
}
void FMPRRackInventory::SetPlanView(bool bEnable)
{
    if (bEnable==bPlanView) return;
    bPlanView=bEnable;
    NextViewRack=Placed.IsEmpty()?INDEX_NONE:0;
}
void FMPRRackInventory::Tick(UWorld* World,TOptional<FVector> ViewLocation)
{
    if (!World || (!Pending && !LoadingMesh)) return;
    if (LoadingDefinitions.IsValid())
    {
        if (!LoadingDefinitions.IsReady()) return;
        Definitions=LoadingDefinitions.Consume();
        if (Definitions) Placed.SetNum(Definitions->Racks.Num());
    }
    if (Definitions && !LoadingMesh)
        LoadingMesh=UAssetManager::GetStreamableManager().RequestAsyncLoad(Definitions->CargoPaths);
    if (LoadingMesh && !LoadingMesh->HasLoadCompleted()) return;
    if (Definitions && LoadingMesh && LoadedMeshes.IsEmpty())
    {
        bRunMeshesAvailable=true;
        for (const auto& Path : Definitions->CargoPaths)
        {
            auto* CargoMesh=Cast<UStaticMesh>(Path.ResolveObject());
            if (!CargoMesh || CargoMesh->GetBoundingBox().GetSize().GetMin()<=0)
            {
                if (LoadedMeshes.Num()<Definitions->FirstRunMesh)
                {
                    UE_LOG(LogTemp,Error,TEXT("MPR_RACK_INVENTORY invalid cargo mesh %s"),*Path.ToString());
                    break;
                }
                UE_LOG(LogTemp,Warning,TEXT("MPR_RACK_INVENTORY invalid carton run mesh %s. Using individual cartons."),*Path.ToString());
                bRunMeshesAvailable=false;
            }
            LoadedMeshes.Add(CargoMesh);
        }
    }
    if (!Definitions || LoadedMeshes.Num()!=Definitions->CargoPaths.Num())
    {
        UE_LOG(LogTemp,Error,TEXT("MPR_RACK_INVENTORY missing or invalid binding file or cargo asset"));
        LoadingMesh.Reset();
        LoadedMeshes.Reset();
        Pending.Reset();
        NextViewRack=INDEX_NONE;
        if (auto Complete=MoveTemp(Done)) Complete(false);
        return;
    }
    if (!bPlanView && bRunMeshesAvailable && F20RunBatches.GetValueOnGameThread()!=0)
    {
        if (!ViewLocation.IsSet())
        {
            if (const auto* Player=World->GetFirstPlayerController())
            {
                FVector Position;
                FRotator Rotation;
                Player->GetPlayerViewPoint(Position,Rotation);
                ViewLocation=Position;
            }
        }
    }
    else ViewLocation.Reset();
    // Finish each pass before starting another, even while the camera is moving.
    // Within the 10 m hysteresis band a 50 cm movement threshold is sufficient.
    const bool bCameraAboveOrOutside=ViewLocation.IsSet() &&
        Definitions->BinWorldBounds.ComputeSquaredDistanceToPoint(*ViewLocation)>FMath::Square(FarDetailDistance);
    if (NextViewRack<=0 && (ViewLocation.IsSet()!=ViewOrigin.IsSet() || bAllBinsDistant!=bCameraAboveOrOutside ||
        (!bCameraAboveOrOutside && ViewLocation.IsSet() && !ViewLocation->Equals(*ViewOrigin,50.))))
    {
        bAllBinsDistant=bCameraAboveOrOutside;
        ViewOrigin=ViewLocation;
        NextViewRack=0;
    }
    if (!Pending && NextViewRack==INDEX_NONE) return;
    const double FrameStart=FPlatformTime::Seconds();
    const double Deadline=Pending?WarehouseInventoryFrameSlice::Deadline(1.):FrameStart+.001;
    if (NextViewRack!=INDEX_NONE)
    {
        // Reserve time for snapshot binding/application during a camera change.
        const double ViewDeadline=Pending?FrameStart+(Deadline-FrameStart)*.5:Deadline;
        const int32 First=NextViewRack;
        while (NextViewRack<Placed.Num() && (NextViewRack==First || FPlatformTime::Seconds()<ViewDeadline))
        {
            const int32 Index=NextViewRack++;
            if (Placed[Index].DisplayedSnapshot && (Placed[Index].bShowingPlan!=bPlanView || Definitions->Racks[Index].IsBin()))
                UpdateCargo(Index,false);
        }
        if (NextViewRack==Placed.Num()) NextViewRack=INDEX_NONE;
    }
    if (!Pending) return;
    if (Resolved.IsEmpty() && !Resolving.IsValid())
        Resolving=Async(EAsyncExecution::ThreadPool,[Map=Definitions,Snapshot=Pending] { return Map->Resolve(*Snapshot); });
    const auto& Levels=World->GetLevels();
    for (bool bFirst=true;NextLevel<Levels.Num() && (bFirst || FPlatformTime::Seconds()<Deadline);bFirst=false)
    {
        auto* Level=Levels[NextLevel];
        if (!Level || NextActor>=Level->Actors.Num()) { ++NextLevel;NextActor=0;continue; }
        AActor* Actor=Level->Actors[NextActor++];
        if (!IsValid(Actor)) continue;
        TInlineComponentArray<UInstancedStaticMeshComponent*> Components(Actor);
        for (auto* C : Components)
            if (C->GetStaticMesh() && Definitions->Meshes.Contains(C->GetStaticMesh()->GetFName())) Supports.Add(C);
    }
    for (bool bFirst=true;NextComponent<Supports.Num() && (bFirst || FPlatformTime::Seconds()<Deadline);bFirst=false)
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
    const int32 FirstRack=NextRack;
    while (NextRack<Placed.Num() && (NextRack==FirstRack || FPlatformTime::Seconds()<Deadline))
    {
        ApplyRack(NextRack++);
    }
    ++ApplyFrames;
    MaxApplyMs=FMath::Max(MaxApplyMs,(FPlatformTime::Seconds()-ApplyStart)*1000);
    if (NextRack==Placed.Num())
    {
        const bool bFoundRack=Placed.ContainsByPredicate([](const FPlacedRack& Rack) { return Rack.Found && !Rack.Ambiguous; });
        UE_LOG(LogTemp,Display,TEXT("MPR_RACK_INVENTORY mapped=%d occupied=%d applyFrames=%d maxApplyMs=%.2f speed=%.2f"),Mapped,Occupied,ApplyFrames,MaxApplyMs,WarehouseInventoryFrameSlice::Speed());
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
        for (const auto& Pair : Rack.CargoByMesh)
            if (auto* Cargo=Pair.Value.Get()) Cargo->SetVisibility(Visible);
    for (const auto& Pair : RunPool)
        if (auto* Cargo=Pair.Value.Get()) Cargo->SetVisibility(Visible);
}
bool FMPRRackInventory::FPlacedRack::IsCargoVisible(int32 MeshIndex,int32 Slot,int32 LevelCount) const
{
    if (bShowingRuns)
    {
        for (const FCartonRun& Run : Stock.CartonRuns)
        {
            const int32 Delta=Slot-Run.FirstSlot;
            if (Delta<0 || Delta>=Run.Length*LevelCount || Delta%LevelCount!=0) continue;
            const auto* Draw=RunsByLength.Find(Run.Length);
            const auto* Cargo=Draw?Draw->Component.Get():nullptr;
            return Cargo && Cargo->IsVisible() && !Cargo->bHiddenInGame;
        }
        return false;
    }
    const auto* Entry=CargoByMesh.Find(MeshIndex);
    auto* Cargo=Entry?Entry->Get():nullptr;
    return Cargo && Cargo->IsVisible() && !Cargo->bHiddenInGame;
}
bool FMPRRackInventory::PickRay(const FVector& Origin,const FVector& Direction,FMPRInventoryHit& Hit) const
{
    if (!bVisible || !Definitions) return false;
    double Closest=Hit.Distance;
    int32 BestRack=INDEX_NONE,BestSlot=INDEX_NONE,BestLevel=0,BestColumn=0;
    FBox BestBounds(ForceInit);
    for (int32 R=0;R<Placed.Num();++R)
    {
        const auto& Rack=Placed[R];
        auto* Support=Rack.Support.Get();
        if (!Rack.DisplayedSnapshot || !Support || !Support->IsVisible() || Support->bHiddenInGame || Support->GetOwner()->IsHidden()) continue;
        const auto& Definition=Definitions->Racks[R];
        double Entry;
        const FBox& Bounds=Rack.bShowingPlan?Definition.PlanBounds:Definition.LocalBounds;
        if (!GHSTwinSelection::IntersectBox(Origin,Direction,Rack.Pose,Bounds,Entry) || Entry>=Closest) continue;
        const int32 Candidates=Rack.bShowingPlan?Rack.Stock.PlanPickSlots.Num():Rack.Stock.StockRows.Num();
        for (int32 J=0; J<Candidates; ++J)
        {
            const int32 I=Rack.bShowingPlan?Rack.Stock.PlanPickSlots[J]:J;
            if (Rack.Stock.StockRows[I]==INDEX_NONE) continue;
            const auto& Stock=Rack.DisplayedSnapshot->Locations[Rack.Stock.StockRows[I]];
            FVector Center,Size;
            int32 Level,Column;
            Definitions->SlotGeometry(Definition,I,Center,Size,Level,Column,Rack.bShowingPlan);
            const FBox SlotBounds=FBox::BuildAABB(Center,Size*.5);
            const bool bOccupied=Stock.State==EGHSInventoryState::Occupied;
            double Distance;
            if (!GHSTwinSelection::IntersectBox(Origin,Direction,Rack.Pose,bOccupied?SlotBounds:GHSLocationInventory::EmptyPickBounds(SlotBounds),Distance) || Distance>=Closest) continue;
            if (bOccupied && !Rack.IsCargoVisible(Definition.CargoMeshIndex(I),I,Definitions->Levels.Num())) continue;
            Closest=Distance;
            BestRack=R;
            BestSlot=I;
            BestLevel=Level;
            BestColumn=Column;
            BestBounds=(bOccupied?SlotBounds:GHSLocationInventory::FloorPalletBaseBounds(SlotBounds)).TransformBy(Rack.Pose);
        }
    }
    if (BestRack==INDEX_NONE) return false;
    const auto& Rack=Placed[BestRack];
    const auto& Stock=Rack.DisplayedSnapshot->Locations[Rack.Stock.StockRows[BestSlot]];
    Hit.OwnerIndex=BestRack;
    Hit.SlotIndex=BestSlot;
    Hit.bFloor=false;
    Hit.Bounds=BestBounds;
    Hit.Distance=Closest;
    Hit.SetMaterial(TEXT("MPR-LOCATION:")+Stock.Id,Stock.Code,Stock.Id);
    Hit.Selection->SetStringField(TEXT("cadId"),Definitions->Racks[BestRack].Cad);
    Hit.Selection->SetNumberField(TEXT("level"),BestLevel);
    Hit.Selection->SetNumberField(TEXT("column"),BestColumn);
    return true;
}

bool FMPRRackInventory::Resolve(const FMPRInventoryHit& Hit,FBox& OutBounds) const
{
    if (Hit.bFloor || !bVisible || !Definitions || !Placed.IsValidIndex(Hit.OwnerIndex)) return false;
    const auto& Rack=Placed[Hit.OwnerIndex];
    auto* Support=Rack.Support.Get();
    if (!Support || !Support->IsVisible() || Support->bHiddenInGame || Support->GetOwner()->IsHidden() ||
        !Rack.DisplayedSnapshot || !Rack.Stock.StockRows.IsValidIndex(Hit.SlotIndex) || Rack.Stock.StockRows[Hit.SlotIndex]==INDEX_NONE) return false;
    if (Rack.bShowingPlan && !Rack.Stock.PlanPickSlots.Contains(Hit.SlotIndex)) return false;
    const auto& Stock=Rack.DisplayedSnapshot->Locations[Rack.Stock.StockRows[Hit.SlotIndex]];
    if (Stock.Id!=Hit.LocationId) return false;
    const bool bOccupied=Stock.State==EGHSInventoryState::Occupied;
    if (bOccupied && !Rack.IsCargoVisible(Definitions->Racks[Hit.OwnerIndex].CargoMeshIndex(Hit.SlotIndex),Hit.SlotIndex,Definitions->Levels.Num())) return false;
    FVector Center,Size;
    int32 Level,Column;
    Definitions->SlotGeometry(Definitions->Racks[Hit.OwnerIndex],Hit.SlotIndex,Center,Size,Level,Column,Rack.bShowingPlan);
    const FBox SlotBounds=FBox::BuildAABB(Center,Size*.5);
    OutBounds=(bOccupied?SlotBounds:GHSLocationInventory::FloorPalletBaseBounds(SlotBounds)).TransformBy(Rack.Pose);
    return true;
}

TSharedPtr<FJsonObject> FMPRRackInventory::Pick(const FVector& Origin,const FVector& Direction) const
{
    FMPRInventoryHit Hit;
    PickRay(Origin,Direction,Hit);
    return Hit.Selection;
}
