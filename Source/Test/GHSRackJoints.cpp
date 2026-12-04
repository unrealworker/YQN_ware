#include "GHSStorageCapacityComponent.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Dom/JsonObject.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Actor.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "WarehouseJsonHttpClient.h"

namespace
{
    using FInstances = UInstancedStaticMeshComponent;
    constexpr const TCHAR* JointPath = TEXT("/Game/GHSZcoolSmartFactory/Inventory/RackJoints/");

    struct FRackPlacement
    {
        FInstances* Parent;
        FTransform Local;
    };

    bool MatchCadPlacement(const FJsonObject& Row, const FTransform& World, FString& Id)
    {
        const TArray<TSharedPtr<FJsonValue>> *Position = nullptr, *Scale = nullptr;
        double Yaw = 0;
        if (!Row.TryGetStringField(TEXT("id"), Id) || Id.IsEmpty()
            || !Row.TryGetNumberField(TEXT("rotation_deg"), Yaw)
            || !Row.TryGetArrayField(TEXT("position_m"), Position) || Position->Num() != 3
            || !Row.TryGetArrayField(TEXT("scale"), Scale) || Scale->Num() != 3) return false;
        const FVector Location((*Position)[0]->AsNumber()*100, -(*Position)[1]->AsNumber()*100, (*Position)[2]->AsNumber()*100);
        const FVector Size((*Scale)[0]->AsNumber(), (*Scale)[1]->AsNumber(), (*Scale)[2]->AsNumber());
        return World.GetLocation().Equals(Location, .1) && World.GetScale3D().Equals(Size, .0001)
            && World.GetRotation().Equals(FRotator(0, -Yaw, 0).Quaternion(), .0001);
    }

    bool SwapMesh(FInstances& Component, UStaticMesh* Mesh)
    {
        const bool WasStatic = Component.IsRegistered() && Component.Mobility == EComponentMobility::Static;
        if (WasStatic) Component.UnregisterComponent();
        const bool Swapped = Component.SetStaticMesh(Mesh);
        if (WasStatic) Component.RegisterComponent();
        return Swapped;
    }

    UStaticMesh* LoadJointMesh(const FString& Name)
    {
        return LoadObject<UStaticMesh>(nullptr, *(FString(JointPath) + Name + TEXT(".") + Name));
    }
}

void UGHSStorageCapacityComponent::InstallRackJoints(const TMap<FString,TSharedPtr<FJsonObject>>& CadGroups)
{
    // Match the actual map instance transforms to the CAD used to generate the joints.
    // A partial level or a locally moved group keeps its original, self-contained racks.
    TMap<FString, FRackPlacement> Placements;
    TMap<FString, FInstances*> Racks;
    for (const FGroup& Group : Groups)
    {
        FInstances* Parent = Group.Component.Get();
        if (!Group.bRack || !Parent) continue;
        const FString Name = Parent->GetStaticMesh()->GetName();
        if (!Name.StartsWith(TEXT("SM_GHS_V2Rack_CAD24_"))) continue;
        const auto* Registry = CadGroups.Find(Name.LeftChop(FString(TEXT("_Capacity")).Len()));
        const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
        if (!Registry || !(*Registry)->TryGetArrayField(TEXT("instances"), Rows)
            || Rows->Num() != Parent->GetInstanceCount() || Racks.Contains(Name)) return;
        for (int32 Index = 0; Index < Rows->Num(); ++Index)
        {
            const auto Row = (*Rows)[Index]->AsObject();
            FTransform Local;
            FString Id;
            if (!Row || !Parent->GetInstanceTransform(Index, Local)
                || !MatchCadPlacement(*Row, Local * Parent->GetComponentTransform(), Id) || Placements.Contains(Id)) return;
            Placements.Add(Id, {Parent, Local});
        }
        Racks.Add(Name, Parent);
    }
    if (Racks.IsEmpty()) return;
    FString Text;
    if (!FFileHelper::LoadFileToString(Text, *(FPaths::ProjectContentDir() / TEXT("GHSTwinUI/data/ghs-rack-joints.json")))) return;
    const auto Manifest = WarehouseJson::ParseObject(Text);
    const TArray<TSharedPtr<FJsonValue>> *Bodies = nullptr, *Joints = nullptr;
    if (!Manifest || Manifest->GetIntegerField(TEXT("version")) != 1 || Manifest->GetStringField(TEXT("root")) != JointPath
        || !Manifest->TryGetArrayField(TEXT("bodies"), Bodies) || Bodies->Num() != Racks.Num()
        || !Manifest->TryGetArrayField(TEXT("joints"), Joints) || Joints->IsEmpty()) return;

    TMap<FInstances*, UStaticMesh*> BodiesToInstall;
    for (const auto& Value : *Bodies)
    {
        const FString Name = Value->AsString();
        FInstances* Parent = Racks.FindRef(Name);
        UStaticMesh* Body = LoadJointMesh(Name);
        if (!Parent || !Body || BodiesToInstall.Contains(Parent)) return;
        BodiesToInstall.Add(Parent, Body);
    }

    TMap<TPair<FInstances*,UStaticMesh*>, TArray<FTransform>> Batches;
    for (const auto& Value : *Joints)
    {
        const auto Row = Value->AsObject();
        const TArray<TSharedPtr<FJsonValue>>* Ids = nullptr;
        double X = 0;
        FString Name;
        if (!Row || !Row->TryGetStringField(TEXT("mesh"), Name) || !Name.StartsWith(TEXT("SM_GHS_RackJoint_"))
            || !Row->TryGetArrayField(TEXT("instances"), Ids) || !Row->TryGetNumberField(TEXT("x_cm"), X)) return;
        UStaticMesh* End = LoadJointMesh(Name);
        if (!End) return;
        for (const auto& Instance : *Ids)
        {
            const FRackPlacement* Placement = Placements.Find(Instance->AsString());
            if (!Placement) return;
            Batches.FindOrAdd({Placement->Parent, End}).Add(FTransform(FVector(X, 0, 0)) * Placement->Local);
        }
    }
    for (const auto& Pair : BodiesToInstall)
    {
        UStaticMesh* Original = Pair.Key->GetStaticMesh();
        if (!SwapMesh(*Pair.Key, Pair.Value))
        {
            RemoveRackJoints();
            return;
        }
        OriginalRackMeshes.Add(Pair.Key, Original);
    }
    for (const auto& Batch : Batches)
    {
        FInstances* Parent = Batch.Key.Key;
        auto* Joint = NewObject<UHierarchicalInstancedStaticMeshComponent>(Parent->GetOwner(), NAME_None, RF_Transient);
        Joint->SetupAttachment(Parent);
        Joint->SetMobility(Parent->Mobility);
        Joint->SetStaticMesh(Batch.Key.Value);
        Joint->SetCollisionEnabled(ECollisionEnabled::NoCollision);
        Joint->SetCanEverAffectNavigation(false);
        Joint->SetGenerateOverlapEvents(false);
        Joint->SetCastShadow(Parent->CastShadow);
        Joint->SetVisibility(Parent->IsVisible());
        Joint->SetHiddenInGame(Parent->bHiddenInGame);
        Joint->AddInstances(Batch.Value, false, false, false);
        Parent->GetOwner()->AddInstanceComponent(Joint);
        Joint->RegisterComponent();
        RackJointComponents.Add(Joint);
    }
}

void UGHSStorageCapacityComponent::RemoveRackJoints()
{
    for (FInstances* Joint : RackJointComponents)
        if (IsValid(Joint)) Joint->DestroyComponent();
    RackJointComponents.Reset();
    for (const auto& Pair : OriginalRackMeshes)
        if (IsValid(Pair.Key) && !Pair.Key->GetOwner()->IsActorBeingDestroyed())
            SwapMesh(*Pair.Key, Pair.Value);
    OriginalRackMeshes.Reset();
}
