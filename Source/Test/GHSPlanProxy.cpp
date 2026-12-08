#include "GHSPlanProxy.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/AssetManager.h"
#include "Engine/Level.h"
#include "Engine/StaticMesh.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Json.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
    using FHISM = UHierarchicalInstancedStaticMeshComponent;
    const FName PlanProxyBlendParameter(TEXT("PlanProxyBlend"));
    enum class EPlanMesh { Near, Blend, Simple };

    float TargetWeight(float CmPerPixel, float Near, float Far)
    {
        if (!FMath::IsFinite(CmPerPixel) || !FMath::IsFinite(Near) || !FMath::IsFinite(Far) || Near < 0 || Far <= Near) return 0.f;
        return FMath::SmoothStep(Near, Far, CmPerPixel);
    }

    FSoftObjectPath AssetPath(const FString& Name)
    {
        if (!Name.StartsWith(TEXT("/Game/"))) return {};
        if (Name.Contains(TEXT("."))) return FSoftObjectPath(Name);
        return FSoftObjectPath(Name + TEXT(".") + FPackageName::GetShortName(Name));
    }

    struct FMeshPair
    {
        FSoftObjectPath Blend, Simple;
        bool RequiresInventory = true;
        bool AlwaysSimple = false;
    };
    struct FSlot
    {
        TStrongObjectPtr<UMaterialInterface> Original;
        TStrongObjectPtr<UMaterialInstanceDynamic> Fade;
        bool HadOverride = false;
    };

    bool SwapMesh(FHISM& Component, UStaticMesh* Mesh)
    {
        if (Component.GetStaticMesh() == Mesh) return true;
        if (!Mesh) return false;
        // Rack joint components are attached to this HISM. Changing its mobility
        // would propagate to the children. Use the same swap as GHSRackJoints.
        const bool Reregister = Component.IsRegistered() && Component.Mobility == EComponentMobility::Static;
        if (Reregister) Component.UnregisterComponent();
        const bool Swapped = Component.SetStaticMesh(Mesh);
        if (Reregister) Component.RegisterComponent();
        return Swapped;
    }

    // MPR draws stock in separate instances. Its shelf and floor meshes reuse
    // the original material slots and do not require the GHS inventory shader.
    FSoftObjectPath MPRTopMesh(const FHISM& Component)
    {
        const UStaticMesh* Mesh = Component.GetStaticMesh();
        if (!Mesh) return {};
        const FString Package = Mesh->GetOutermost()->GetName();
        const bool IsRack = Package.StartsWith(TEXT("/Game/MPRWarehouse/InteriorCAD20261112/Meshes/SM_MPR_CADRack_"));
        const bool IsFloor = Component.ComponentHasTag(TEXT("MPRInventoryFloor")) &&
            Package == TEXT("/Game/GHSZcoolSmartFactory/DoublePallet/Meshes/SM_GHS_Presentation_CargoLow");
        if (!IsRack && !IsFloor) return {};
        return AssetPath(TEXT("/Game/MPRWarehouse/Inventory/Plan/") + Mesh->GetName());
    }

    struct FMPRMeshSwap
    {
        TStrongObjectPtr<UStaticMesh> Original;
        TWeakObjectPtr<UStaticMesh> Applied;
        FSoftObjectPath Destination;
    };

    struct FBinding
    {
        TStrongObjectPtr<UStaticMesh> Original;
        TWeakObjectPtr<UStaticMesh> Blend, Simple;
        TArray<FSlot> Slots;
        EPlanMesh Mode = EPlanMesh::Near;
        float Weight = 0.f;
        bool AlwaysSimple = false;

        UStaticMesh* Mesh(EPlanMesh Stage) const
        {
            if (Stage == EPlanMesh::Simple) return Simple.Get();
            return Stage == EPlanMesh::Blend ? Blend.Get() : Original.Get();
        }

        bool Matches(const FHISM& Component) const
        {
            if (Component.GetStaticMesh() != Mesh(Mode) || Component.GetNumMaterials() != Slots.Num()) return false;
            for (int32 I = 0; I < Slots.Num(); ++I)
            {
                UMaterialInterface* Expected = Mode == EPlanMesh::Near ? Slots[I].Original.Get() : Slots[I].Fade.Get();
                if (Component.GetMaterial(I) != Expected) return false;
            }
            return true;
        }

        void Restore(FHISM& Component)
        {
            if (Mode == EPlanMesh::Near) return;
            if (const AActor* Owner = Component.GetOwner(); Owner && Owner->IsActorBeingDestroyed()) return;
            // UE accepts a compiling source mesh and refreshes its render data
            // when compilation finishes. Restore the binding before releasing it.
            if (Component.GetStaticMesh() == Mesh(Mode))
            {
                const bool Restored = SwapMesh(Component, Original.Get());
                ensureMsgf(Restored, TEXT("Could not restore plan mesh on %s"), *Component.GetPathName());
            }
            const bool OriginalMesh = Component.GetStaticMesh() == Original.Get();
            for (int32 I = 0; I < Slots.Num(); ++I)
                if (Component.GetMaterial(I) == Slots[I].Fade.Get())
                    Component.SetMaterial(I, OriginalMesh && Slots[I].HadOverride ? Slots[I].Original.Get() : nullptr);
            Mode = EPlanMesh::Near;
            Weight = 0.f;
        }

        bool Update(FHISM& Component, float Target, float Delta, bool Sync, int32& Switches)
        {
            if (!Matches(Component)) return false;
            // Single-top-layer racks are a 2D representation at every zoom.
            // Enter them directly: fading through the old multi-layer mesh
            // would briefly reintroduce the edges this representation removes.
            const float Next = AlwaysSimple ? 1.f : FMath::FInterpConstantTo(Weight, Target, Delta, 1.f / .18f);
            const EPlanMesh NextMode = Next <= 0 ? EPlanMesh::Near : Next >= 1 ? EPlanMesh::Simple : EPlanMesh::Blend;
            if (NextMode != Mode)
            {
                UStaticMesh* NextMesh = Mesh(NextMode);
                if (!NextMesh || (NextMode != EPlanMesh::Near && NextMesh->IsCompiling()) || !SwapMesh(Component, NextMesh)) return false;
                for (int32 I = 0; I < Slots.Num(); ++I)
                {
                    const FSlot& Slot = Slots[I];
                    if (NextMode == EPlanMesh::Near)
                        Component.SetMaterial(I, Slot.HadOverride ? Slot.Original.Get() : nullptr);
                    else if (Mode == EPlanMesh::Near)
                        Component.SetMaterial(I, Slot.Fade.Get());
                }
                ++Switches;
            }
            if (NextMode != EPlanMesh::Near)
                for (const FSlot& Slot : Slots)
                {
                    if (Sync || Mode == EPlanMesh::Near)
                        if (auto* Source = Cast<UMaterialInstance>(Slot.Original.Get())) Slot.Fade->CopyInterpParameters(Source);
                    if (Weight != Next || Mode == EPlanMesh::Near)
                        Slot.Fade->SetScalarParameterValue(PlanProxyBlendParameter, Next);
                }
            Weight = Next;
            Mode = NextMode;
            return true;
        }
    };
}

struct FGHSPlanProxy::FState
{
    TWeakObjectPtr<UWorld> World;
    TMap<FSoftObjectPath, FMeshPair> Meshes;
    TSet<FName> SourceNames;
    TMap<FSoftObjectPath, FSoftObjectPath> Materials;
    TSharedPtr<FStreamableHandle> Load;
    TSet<TWeakObjectPtr<FHISM>> Candidates;
    TMap<TWeakObjectPtr<AActor>, int32> OwnerComponentCounts;
    TMap<TWeakObjectPtr<FHISM>, FBinding> Bindings;
    TMap<FSoftObjectPath, TSharedPtr<FStreamableHandle>> MPRLoads;
    TMap<TWeakObjectPtr<FHISM>, FMPRMeshSwap> MPRSwaps;
    TArray<TWeakObjectPtr<AActor>> NewActors;
    FDelegateHandle LevelHandle, SpawnHandle;
    bool Rescan = true;
    float SinceSync = .2f, Scale = 0.f, Target = 0.f;
    int32 Switches = 0;
    FString Status = TEXT("manifestUnavailable");

    bool ReadManifest()
    {
        FString Text;
        TSharedPtr<FJsonObject> Json;
        const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
        const TSharedPtr<FJsonObject>* Palette = nullptr;
        int32 Version = 0;
        if (!FFileHelper::LoadFileToString(Text, *(FPaths::ProjectContentDir() / TEXT("GHSTwinUI/data/plan-proxy.json")))
            || !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Json) || !Json
            || !Json->TryGetNumberField(TEXT("schemaVersion"), Version) || Version != 1
            || !Json->TryGetArrayField(TEXT("meshes"), Rows) || !Json->TryGetObjectField(TEXT("materials"), Palette)) return false;

        TArray<FSoftObjectPath> Targets;
        for (const auto& Value : *Rows)
        {
            const auto Row = Value->AsObject();
            FString Source, Blend, Simple;
            if (!Row || !Row->TryGetStringField(TEXT("source"), Source) || !Row->TryGetStringField(TEXT("blend"), Blend)
                || !Row->TryGetStringField(TEXT("simple"), Simple)) return false;
            FMeshPair Pair{AssetPath(Blend), AssetPath(Simple)};
            if (Row->HasField(TEXT("requiresInventory")) && !Row->TryGetBoolField(TEXT("requiresInventory"), Pair.RequiresInventory)) return false;
            if (Row->HasField(TEXT("alwaysSimple")) && !Row->TryGetBoolField(TEXT("alwaysSimple"), Pair.AlwaysSimple)) return false;
            const FSoftObjectPath SourcePath = AssetPath(Source);
            if (!SourcePath.IsValid() || !Pair.Blend.IsValid() || !Pair.Simple.IsValid()
                || SourcePath == Pair.Blend || SourcePath == Pair.Simple || Pair.Blend == Pair.Simple) return false;
            Meshes.Add(SourcePath, Pair);
            SourceNames.Add(SourcePath.GetAssetPath().GetAssetName());
            Targets.AddUnique(Pair.Blend);
            Targets.AddUnique(Pair.Simple);
        }
        for (const auto& Entry : (*Palette)->Values)
        {
            FString Destination;
            if (!Entry.Value->TryGetString(Destination)) return false;
            const FSoftObjectPath SourcePath = AssetPath(FString(Entry.Key.ToView())), FadePath = AssetPath(Destination);
            if (!SourcePath.IsValid() || !FadePath.IsValid() || SourcePath == FadePath) return false;
            Materials.Add(SourcePath, FadePath);
            Targets.AddUnique(FadePath);
        }
        if (Meshes.IsEmpty() || Materials.IsEmpty()) return false;
        Load = UAssetManager::GetStreamableManager().RequestAsyncLoad(MoveTemp(Targets));
        return Load.IsValid();
    }

    void Inspect(AActor* Actor)
    {
        if (!IsValid(Actor)) return;
        TInlineComponentArray<FHISM*> Components(Actor);
        for (FHISM* Component : Components)
        {
            if (!MPRSwaps.Contains(Component))
            {
                const FSoftObjectPath TopMesh = MPRTopMesh(*Component);
                if (TopMesh.IsValid())
                {
                    if (!MPRLoads.Contains(TopMesh))
                        MPRLoads.Add(TopMesh, UAssetManager::GetStreamableManager().RequestAsyncLoad(TopMesh));
                    auto& Swap = MPRSwaps.Add(Component);
                    Swap.Original.Reset(Component->GetStaticMesh());
                    Swap.Destination = TopMesh;
                }
            }
            // Before inventory startup the rack may still use the same-named
            // capacity mesh. Prepare waits for the exact manifest package.
            if (Component->GetStaticMesh() && SourceNames.Contains(Component->GetStaticMesh()->GetFName()))
            {
                Candidates.Add(Component);
                OwnerComponentCounts.Add(Actor, Actor->GetComponents().Num());
            }
        }
    }

    void UpdateMPRMeshes()
    {
        for (auto It = MPRSwaps.CreateIterator(); It; ++It)
        {
            auto* Component = It.Key().Get();
            auto& Swap = It.Value();
            if (!Component) { It.RemoveCurrent(); continue; }
            if (Swap.Applied.IsValid() || !Component->IsRegistered() || Component->GetStaticMesh()!=Swap.Original.Get()) continue;
            if (auto* Mesh = Cast<UStaticMesh>(Swap.Destination.ResolveObject()); Mesh && !Mesh->IsCompiling())
                if (SwapMesh(*Component, Mesh)) Swap.Applied = Mesh;
        }
    }

    bool Prepare(FHISM& Component, FBinding& Binding) const
    {
        UStaticMesh* Source = Component.GetStaticMesh();
        if (!Source || !Component.IsRegistered()) return false;
        const FMeshPair* Pair = Meshes.Find(FSoftObjectPath(Source));
        if (!Pair || (Pair->RequiresInventory && Component.NumCustomDataFloats < 5)) return false;
        auto* Blend = Cast<UStaticMesh>(Pair->Blend.ResolveObject());
        auto* Simple = Cast<UStaticMesh>(Pair->Simple.ResolveObject());
        const int32 Count = Source->GetStaticMaterials().Num();
        if (!Blend || !Simple || Blend->IsCompiling() || Simple->IsCompiling() || Count <= 0
            || Blend->GetFName() != Source->GetFName() || Simple->GetFName() != Source->GetFName()
            || Blend->GetStaticMaterials().Num() != Count || Simple->GetStaticMaterials().Num() != Count
            || Component.GetNumMaterials() != Count) return false;
        bool InventoryReady = false;
        TArray<UMaterialInterface*> FadeParents;
        for (int32 I = 0; I < Count; ++I)
        {
            UMaterialInterface* Original = Component.GetMaterial(I);
            auto* Dynamic = Cast<UMaterialInstanceDynamic>(Original);
            UMaterialInterface* Parent = Dynamic ? Dynamic->Parent.Get() : Original;
            if (!Parent) return false;
            const FSoftObjectPath* FadePath = Materials.Find(FSoftObjectPath(Parent));
            auto* FadeParent = FadePath ? Cast<UMaterialInterface>(FadePath->ResolveObject()) : nullptr;
            float Value = 0.f;
            if (!FadeParent || !FadeParent->GetScalarParameterValue(FMaterialParameterInfo(PlanProxyBlendParameter), Value)) return false;
            const bool IsInventory = Dynamic && Original->GetScalarParameterValue(FMaterialParameterInfo(TEXT("InventoryMaskVersion")), Value) && Value == 1.f;
            if (IsInventory && (!FadeParent->GetScalarParameterValue(FMaterialParameterInfo(TEXT("InventoryMaskVersion")), Value) || Value != 1.f)) return false;
            InventoryReady |= IsInventory;
            FadeParents.Add(FadeParent);
        }
        if (Pair->RequiresInventory && !InventoryReady) return false;
        Binding.Original.Reset(Source);
        Binding.Blend = Blend;
        Binding.Simple = Simple;
        Binding.AlwaysSimple = Pair->AlwaysSimple;
        for (int32 I = 0; I < Count; ++I)
        {
            FSlot& Slot = Binding.Slots.AddDefaulted_GetRef();
            Slot.Original.Reset(Component.GetMaterial(I));
            Slot.HadOverride = Component.OverrideMaterials.IsValidIndex(I) && Component.OverrideMaterials[I] != nullptr;
            Slot.Fade.Reset(UMaterialInstanceDynamic::Create(FadeParents[I], GetTransientPackage()));
            if (!Slot.Fade.IsValid()) return false;
        }
        return true;
    }
};

FGHSPlanProxy::FGHSPlanProxy(UWorld& World) : State(MakeUnique<FState>())
{
    State->World = &World;
    if (!State->ReadManifest()) return;
    State->Status = TEXT("loading");
    State->LevelHandle = World.OnLevelsChanged().AddLambda([this]{ State->Rescan = true; });
    State->SpawnHandle = World.AddOnActorSpawnedHandler(FOnActorSpawned::FDelegate::CreateLambda(
        [this](AActor* Actor){ State->NewActors.Add(Actor); }));
}

FGHSPlanProxy::~FGHSPlanProxy()
{
    if (UWorld* World = State->World.Get())
    {
        World->OnLevelsChanged().Remove(State->LevelHandle);
        World->RemoveOnActorSpawnedHandler(State->SpawnHandle);
    }
    for (auto& Entry : State->Bindings)
        if (auto* Component = Entry.Key.Get()) Entry.Value.Restore(*Component);
    for (auto& Entry : State->MPRSwaps)
        if (auto* Component = Entry.Key.Get(); Component && IsValid(Component->GetOwner()) &&
            !Component->GetOwner()->IsActorBeingDestroyed() && Entry.Value.Applied.IsValid() &&
            Component->GetStaticMesh()==Entry.Value.Applied.Get())
            SwapMesh(*Component, Entry.Value.Original.Get());
}

void FGHSPlanProxy::Update(float CmPerPixel, float Near, float Far, float DeltaSeconds)
{
    auto& S = *State;
    S.Scale = CmPerPixel;
    S.Target = TargetWeight(CmPerPixel, Near, Far);
    if (!S.Load || !S.Load->HasLoadCompleted() || !S.World.IsValid()) return;
    S.Status = TEXT("ready");
    S.SinceSync += DeltaSeconds;
    const bool Sync = S.SinceSync >= .2f;
    if (Sync)
    {
        S.SinceSync = 0;
        if (S.Rescan)
        {
            for (ULevel* Level : S.World->GetLevels())
                if (Level) for (AActor* Actor : Level->Actors) S.Inspect(Actor);
            S.Rescan = false;
        }
        // Rack joint HISMs are created on existing rack actors after inventory
        // initialization. No actor-spawn or level-added event fires for them.
        for (auto It = S.OwnerComponentCounts.CreateIterator(); It; ++It)
        {
            AActor* Owner = It.Key().Get();
            if (!Owner) { It.RemoveCurrent(); continue; }
            if (Owner->GetComponents().Num() != It.Value()) S.NewActors.Add(Owner);
        }
        for (const auto& Actor : S.NewActors) S.Inspect(Actor.Get());
        S.NewActors.Reset();
        S.UpdateMPRMeshes();
        for (auto It = S.Candidates.CreateIterator(); It; ++It)
        {
            FHISM* Component = It->Get();
            if (!Component) { It.RemoveCurrent(); continue; }
            if (S.Bindings.Contains(*It)) continue;
            FBinding Binding;
            if (S.Prepare(*Component, Binding)) S.Bindings.Add(*It, MoveTemp(Binding));
        }
    }
    for (auto It = S.Bindings.CreateIterator(); It; ++It)
    {
        FHISM* Component = It.Key().Get();
        if (Component && It.Value().Update(*Component, S.Target, DeltaSeconds, Sync, S.Switches)) continue;
        if (Component) It.Value().Restore(*Component);
        It.RemoveCurrent();
    }
}

FString FGHSPlanProxy::Report() const
{
    int32 Near = 0, Blend = 0, Simple = 0;
    float Weight = 0;
    for (const auto& Entry : State->Bindings)
    {
        switch (Entry.Value.Mode)
        {
        case EPlanMesh::Near: ++Near; break;
        case EPlanMesh::Blend: ++Blend; break;
        case EPlanMesh::Simple: ++Simple; break;
        }
        Weight = FMath::Max(Weight, Entry.Value.Weight);
    }
    int32 MPRSingleLayer = 0;
    for (const auto& Entry : State->MPRSwaps)
        if (Entry.Key.IsValid() && Entry.Value.Applied.IsValid()) ++MPRSingleLayer;
    return FString::Printf(TEXT("{\"active\":true,\"status\":\"%s\",\"cmPerPixel\":%.4f,\"target\":%.4f,\"weight\":%.4f,\"candidates\":%d,\"near\":%d,\"blend\":%d,\"simple\":%d,\"switches\":%d,\"mprSingleLayer\":%d}"),
        *State->Status, State->Scale, State->Target, Weight, State->Candidates.Num(), Near, Blend, Simple, State->Switches, MPRSingleLayer);
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSPlanProxyScaleTest, "Test.GHS.PlanProxy.ScaleAndRestore",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FGHSPlanProxyScaleTest::RunTest(const FString& Parameters)
{
    TestTrue(TEXT("Inventory readiness is required by default"), FMeshPair{}.RequiresInventory);
    TestFalse(TEXT("Existing entries retain distance transitions"), FMeshPair{}.AlwaysSimple);
    TestEqual(TEXT("Close plan uses original"), TargetWeight(9.5f, 9.5f, 13.f), 0.f);
    TestEqual(TEXT("Wide plan uses simple"), TargetWeight(13.f, 9.5f, 13.f), 1.f);
    TestEqual(TEXT("Midpoint is balanced"), TargetWeight(11.25f, 9.5f, 13.f), .5f);
    TestEqual(TEXT("Reversed thresholds keep original"), TargetWeight(20, 13, 9), 0.f);
    TestEqual(TEXT("Collapsed interval keeps original"), TargetWeight(20, 10, 10), 0.f);

    // Leaving the plan calls the same Restore used below, with no interpolation delay.
    auto* Source = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
    auto* Blend = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
    auto* Simple = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));
    if (!TestTrue(TEXT("Fixture meshes"), Source && Blend && Simple)) return false;
    auto* Component = NewObject<FHISM>(GetTransientPackage());
    Component->SetStaticMesh(Source);
    FBinding Binding;
    Binding.Original.Reset(Source);
    Binding.Blend = Blend;
    Binding.Simple = Simple;
    FSlot& Slot = Binding.Slots.AddDefaulted_GetRef();
    Slot.Original.Reset(Component->GetMaterial(0));
    Slot.Fade.Reset(UMaterialInstanceDynamic::Create(Slot.Original.Get(), GetTransientPackage()));
    int32 Switches = 0;
    TestTrue(TEXT("Progress through transition"), Binding.Update(*Component, 1.f, .09f, false, Switches));
    TestTrue(TEXT("Intermediate geometry"), Component->GetStaticMesh() == Blend);
    TestTrue(TEXT("Temporal midpoint"), FMath::IsNearlyEqual(Binding.Weight, .5f));
    TestTrue(TEXT("Reach high mode"), Binding.Update(*Component, 1.f, .2f, false, Switches));
    TestTrue(TEXT("High geometry"), Component->GetStaticMesh() == Simple);
    TestTrue(TEXT("Stable high state"), Binding.Update(*Component, 1.f, .2f, true, Switches));
    TestEqual(TEXT("Only switch on boundaries"), Switches, 2);
    Binding.Restore(*Component);
    TestTrue(TEXT("Restore original mesh"), Component->GetStaticMesh() == Source);
    TestTrue(TEXT("Restore original material"), Component->GetMaterial(0) == Slot.Original.Get());
    TestEqual(TEXT("No residual plan fade in perspective"), Binding.Weight, 0.f);

    // The same lifecycle must restore an inventory material override as well
    // as the original mesh when leaving the all-distance 2D representation.
    auto* InventoryOverride = UMaterialInstanceDynamic::Create(Slot.Original.Get(), GetTransientPackage());
    Component->SetMaterial(0, InventoryOverride);
    Slot.Original.Reset(InventoryOverride);
    Slot.HadOverride = true;
    Binding.AlwaysSimple = true;
    Switches = 0;
    TestTrue(TEXT("Single top enters at close scale without a transition frame"),
        Binding.Update(*Component, TargetWeight(2.f, 9.5f, 13.f), 0.f, false, Switches));
    TestTrue(TEXT("Close single top geometry"), Component->GetStaticMesh() == Simple);
    TestEqual(TEXT("Single top coverage is fully opaque immediately"), Binding.Weight, 1.f);
    for (const float Scale : {2.f, 11.25f, 20.f, 2.f})
    {
        TestTrue(TEXT("Single top survives zoom and inventory sync"),
            Binding.Update(*Component, TargetWeight(Scale, 9.5f, 13.f), .016f, true, Switches));
        TestTrue(TEXT("Zoom never exposes multi-layer source or blend"), Component->GetStaticMesh() == Simple);
        TestEqual(TEXT("Zoom never dithers single top"), Binding.Weight, 1.f);
    }
    TestEqual(TEXT("Single top only swaps once across all zoom levels"), Switches, 1);
    Binding.Restore(*Component);
    TestTrue(TEXT("Single top restores original 3D mesh"), Component->GetStaticMesh() == Source);
    TestTrue(TEXT("Single top restores original inventory material override"), Component->GetMaterial(0) == InventoryOverride);
    TestEqual(TEXT("Single top leaves no 3D fade"), Binding.Weight, 0.f);
    return true;
}
#endif
