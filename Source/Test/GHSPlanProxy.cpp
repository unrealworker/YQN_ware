#include "GHSPlanProxy.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/AssetManager.h"
#include "Engine/Level.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Json.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "TextureResource.h"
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
        TSet<int32> KeepOriginalSlots;
    };
    struct FPlanTile
    {
        FSoftObjectPath Mesh, Material;
        FVector Center;
        FVector2D Size;
    };

    bool ReadTile(const FJsonObject& Row, const FString& SharedMesh, FPlanTile& Tile)
    {
        FString Material, Mesh = SharedMesh;
        if (Row.HasField(TEXT("mesh")) && !Row.TryGetStringField(TEXT("mesh"), Mesh)) return false;
        Tile.Mesh = Mesh == TEXT("/Engine/BasicShapes/Plane.Plane") ? FSoftObjectPath(Mesh) : AssetPath(Mesh);
        const TArray<TSharedPtr<FJsonValue>> *Center = nullptr, *Size = nullptr;
        if (!Tile.Mesh.IsValid() || !Row.TryGetStringField(TEXT("material"), Material)
            || !Row.TryGetArrayField(TEXT("center"), Center) || Center->Num() != 3
            || !Row.TryGetArrayField(TEXT("size"), Size) || Size->Num() != 2) return false;
        Tile.Material = AssetPath(Material);
        for (int32 I = 0; I < 3; ++I)
            if (!(*Center)[I]->TryGetNumber(Tile.Center[I]) || !FMath::IsFinite(Tile.Center[I])) return false;
        for (int32 I = 0; I < 2; ++I)
            if (!(*Size)[I]->TryGetNumber(Tile.Size[I]) || !FMath::IsFinite(Tile.Size[I]) || Tile.Size[I] <= 0) return false;
        return Tile.Material.IsValid();
    }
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

    struct FBinding
    {
        TStrongObjectPtr<UStaticMesh> Original;
        TWeakObjectPtr<UStaticMesh> Blend, Simple;
        TArray<FSlot> Slots;
        EPlanMesh Mode = EPlanMesh::Near;
        float Weight = 0.f;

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
                UMaterialInterface* Expected = Mode == EPlanMesh::Near || !Slots[I].Fade ? Slots[I].Original.Get() : Slots[I].Fade.Get();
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
            {
                const FSlot& Slot = Slots[I];
                if (!Slot.Fade && Slot.HadOverride) continue;
                UMaterialInterface* Applied = Slot.Fade ? static_cast<UMaterialInterface*>(Slot.Fade.Get()) : Slot.Original.Get();
                if (Component.GetMaterial(I) == Applied)
                    Component.SetMaterial(I, OriginalMesh && Slot.HadOverride ? Slot.Original.Get() : nullptr);
            }
            Mode = EPlanMesh::Near;
            Weight = 0.f;
        }

        bool Update(FHISM& Component, float Target, float Delta, bool Sync, int32& Switches)
        {
            if (!Matches(Component)) return false;
            const float Next = FMath::FInterpConstantTo(Weight, Target, Delta, 1.f / .18f);
            const EPlanMesh NextMode = Next <= 0 ? EPlanMesh::Near : Next >= 1 ? EPlanMesh::Simple : EPlanMesh::Blend;
            if (NextMode != Mode)
            {
                UStaticMesh* NextMesh = Mesh(NextMode);
                if (!NextMesh || (NextMode != EPlanMesh::Near && NextMesh->IsCompiling()) || !SwapMesh(Component, NextMesh)) return false;
                for (int32 I = 0; I < Slots.Num(); ++I)
                {
                    const FSlot& Slot = Slots[I];
                    // Inventory owns this existing override on the HISM; changing
                    // its mesh leaves that exact material instance bound.
                    if (!Slot.Fade && Slot.HadOverride) continue;
                    if (NextMode == EPlanMesh::Near)
                        Component.SetMaterial(I, Slot.HadOverride ? Slot.Original.Get() : nullptr);
                    else if (Mode == EPlanMesh::Near)
                        Component.SetMaterial(I, Slot.Fade ? static_cast<UMaterialInterface*>(Slot.Fade.Get()) : Slot.Original.Get());
                }
                ++Switches;
            }
            if (NextMode != EPlanMesh::Near)
                for (const FSlot& Slot : Slots)
                {
                    if (!Slot.Fade) continue;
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
    int32 Method = 1;
    TWeakObjectPtr<UWorld> World;
    TMap<FSoftObjectPath, FMeshPair> Meshes;
    TSet<FName> SourceNames;
    TMap<FSoftObjectPath, FSoftObjectPath> Materials;
    TSharedPtr<FStreamableHandle> Load;
    TSet<TWeakObjectPtr<FHISM>> Candidates;
    TMap<TWeakObjectPtr<AActor>, int32> OwnerComponentCounts;
    TMap<TWeakObjectPtr<FHISM>, FBinding> Bindings;
    TArray<FPlanTile> Tiles;
    TWeakObjectPtr<AActor> TileActor;
    TArray<TWeakObjectPtr<UMaterialInstanceDynamic>> TileMaterials;
    float TileWeight = 0.f;
    int32 Textures = 0, TextureMinMips = 0, TextureMinWidth = 0, TextureMinResidentMips = 0, TextureNotReady = 0;
    FString FirstTextureProblem;
    TArray<TWeakObjectPtr<AActor>> NewActors;
    FDelegateHandle LevelHandle, SpawnHandle;
    bool Rescan = true;
    bool CompleteSet = false;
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
        const TCHAR* File = Method == 2 ? TEXT("plan-basemap.json") : TEXT("plan-proxy.json");
        if (!FFileHelper::LoadFileToString(Text, *(FPaths::ProjectContentDir() / TEXT("GHSTwinUI/data") / File))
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
            FMeshPair Pair;
            Pair.Blend = AssetPath(Blend);
            Pair.Simple = AssetPath(Simple);
            if (Row->HasField(TEXT("requiresInventory")) && !Row->TryGetBoolField(TEXT("requiresInventory"), Pair.RequiresInventory)) return false;
            if (Row->HasField(TEXT("keepOriginalSlots")))
            {
                const TArray<TSharedPtr<FJsonValue>>* Slots;
                if (!Row->TryGetArrayField(TEXT("keepOriginalSlots"), Slots)) return false;
                for (const auto& Slot : *Slots)
                {
                    double Index = 0;
                    if (!Slot->TryGetNumber(Index) || !FMath::IsFinite(Index) || Index < 0 || Index > MAX_int32 || Index != int32(Index)) return false;
                    Pair.KeepOriginalSlots.Add(int32(Index));
                }
            }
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
        if (Method == 2)
        {
            FString SharedMesh = TEXT("/Engine/BasicShapes/Plane.Plane");
            if (Json->HasField(TEXT("tileMesh")) && !Json->TryGetStringField(TEXT("tileMesh"), SharedMesh)) return false;
            const TArray<TSharedPtr<FJsonValue>>* TileRows = nullptr;
            if (!Json->TryGetArrayField(TEXT("tiles"), TileRows) || TileRows->IsEmpty()) return false;
            for (const auto& Value : *TileRows)
            {
                const auto Row = Value->AsObject();
                FPlanTile Tile;
                if (!Row || !ReadTile(*Row, SharedMesh, Tile)) return false;
                Targets.AddUnique(Tile.Mesh);
                Targets.AddUnique(Tile.Material);
                Tiles.Add(Tile);
            }
        }
        Load = UAssetManager::GetStreamableManager().RequestAsyncLoad(MoveTemp(Targets));
        return Load.IsValid();
    }

    void Inspect(AActor* Actor)
    {
        if (!IsValid(Actor)) return;
        TInlineComponentArray<FHISM*> Components(Actor);
        for (FHISM* Component : Components)
            // Before inventory startup the rack may still use the same-named
            // capacity mesh. Prepare waits for the exact manifest package.
            if (Component->GetStaticMesh() && SourceNames.Contains(Component->GetStaticMesh()->GetFName()))
            {
                Candidates.Add(Component);
                OwnerComponentCounts.Add(Actor, Actor->GetComponents().Num());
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
        for (const int32 Slot : Pair->KeepOriginalSlots) if (Slot >= Count) return false;
        for (int32 I = 0; I < Count; ++I)
        {
            UMaterialInterface* Original = Component.GetMaterial(I);
            auto* Dynamic = Cast<UMaterialInstanceDynamic>(Original);
            UMaterialInterface* Parent = Dynamic ? Dynamic->Parent.Get() : Original;
            if (!Parent) return false;
            float Value = 0.f;
            const bool IsInventory = Dynamic && Original->GetScalarParameterValue(FMaterialParameterInfo(TEXT("InventoryMaskVersion")), Value) && Value == 1.f;
            InventoryReady |= IsInventory;
            if (Pair->KeepOriginalSlots.Contains(I))
            {
                FadeParents.Add(nullptr);
                continue;
            }
            const FSoftObjectPath* FadePath = Materials.Find(FSoftObjectPath(Parent));
            auto* FadeParent = FadePath ? Cast<UMaterialInterface>(FadePath->ResolveObject()) : nullptr;
            if (!FadeParent || !FadeParent->GetScalarParameterValue(FMaterialParameterInfo(PlanProxyBlendParameter), Value)) return false;
            if (IsInventory && (!FadeParent->GetScalarParameterValue(FMaterialParameterInfo(TEXT("InventoryMaskVersion")), Value) || Value != 1.f)) return false;
            FadeParents.Add(FadeParent);
        }
        if (Pair->RequiresInventory && !InventoryReady) return false;
        Binding.Original.Reset(Source);
        Binding.Blend = Blend;
        Binding.Simple = Simple;
        for (int32 I = 0; I < Count; ++I)
        {
            FSlot& Slot = Binding.Slots.AddDefaulted_GetRef();
            Slot.Original.Reset(Component.GetMaterial(I));
            Slot.HadOverride = Component.OverrideMaterials.IsValidIndex(I) && Component.OverrideMaterials[I] != nullptr;
            if (!FadeParents[I]) continue;
            Slot.Fade.Reset(UMaterialInstanceDynamic::Create(FadeParents[I], GetTransientPackage()));
            if (!Slot.Fade.IsValid()) return false;
        }
        return true;
    }

    bool AllSourcesBound() const
    {
        if (Bindings.Num() != Candidates.Num() || Bindings.Num() < Meshes.Num()) return false;
        TSet<UStaticMesh*> Sources;
        for (const auto& Entry : Bindings) Sources.Add(Entry.Value.Original.Get());
        return Sources.Num() == Meshes.Num();
    }

    bool CanShowTiles() const
    {
        if (!CompleteSet) return false;
        for (const auto& Entry : Bindings)
        {
            const FHISM* C = Entry.Key.Get();
            if (!C || !C->IsRegistered() || !C->IsVisible() || C->bHiddenInGame || !IsValid(C->GetOwner())
                || C->GetOwner()->IsHidden() || !C->GetOwner()->GetLevel()->bIsVisible) return false;
        }
        return true;
    }

    void RemoveTiles()
    {
        if (auto* Actor = TileActor.Get()) Actor->Destroy();
        TileActor.Reset();
        TileMaterials.Reset();
        TileWeight = 0.f;
    }

    bool PrepareTiles()
    {
        if (TileActor.IsValid()) return true;
        // Validate the entire layer before switching even one rack to the baked image.
        TSet<UTexture2D*> Seen;
        TextureMinMips = TextureMinWidth = TextureMinResidentMips = MAX_int32;
        TextureNotReady = 0;
        FirstTextureProblem.Reset();
        bool ValidAssets = true;
        static const FName Parameters[] = {TEXT("GroundTexture"), TEXT("StaticTexture"), TEXT("DepthTexture")};
        for (const FPlanTile& Tile : Tiles)
        {
            auto* Mesh = Cast<UStaticMesh>(Tile.Mesh.ResolveObject());
            auto* Material = Cast<UMaterialInterface>(Tile.Material.ResolveObject());
            float Parameter = 0.f;
            if (!Mesh || Mesh->IsCompiling() || !Material || !Material->GetScalarParameterValue(FMaterialParameterInfo(PlanProxyBlendParameter), Parameter))
                ValidAssets = false;
            for (const FName Name : Parameters)
            {
                UTexture* Bound = nullptr;
                auto* Texture = Material && Material->GetTextureParameterValue(FMaterialParameterInfo(Name), Bound, true) ? Cast<UTexture2D>(Bound) : nullptr;
                if (Texture && Seen.Contains(Texture)) continue;
                if (Texture) Seen.Add(Texture);
                const FTextureResource* Resource = Texture ? Texture->GetResource() : nullptr;
                bool Initialized = Resource && Resource->IsInitialized() && !Resource->IsProxy();
#if WITH_EDITOR
                Initialized = Initialized && !Texture->IsDefaultTexture();
#endif
                const int32 Width = Initialized ? Texture->GetSizeX() : 0;
                const int32 Mips = Initialized ? Texture->GetNumMips() : 0;
                const int32 Resident = Initialized ? Texture->GetNumResidentMips() : 0;
                TextureMinWidth = FMath::Min(TextureMinWidth, Width);
                TextureMinMips = FMath::Min(TextureMinMips, Mips);
                TextureMinResidentMips = FMath::Min(TextureMinResidentMips, Resident);
                const bool StreamingReady = Initialized && !Texture->HasPendingInitOrStreaming() && Texture->IsFullyStreamedIn();
                if (StreamingReady && Width > 0 && Mips > 1 && Resident > 0 && Texture->NeverStream) continue;
                ++TextureNotReady;
                if (FirstTextureProblem.IsEmpty())
                    FirstTextureProblem = FString::Printf(TEXT("%s %s (%s, resource=%d, width=%d, mips=%d, resident=%d, neverStream=%d, streamingReady=%d)"),
                        *Tile.Material.ToString(), *Name.ToString(), *GetPathNameSafe(Texture), Initialized, Width, Mips, Resident, Texture && Texture->NeverStream, StreamingReady);
            }
        }
        Textures = Seen.Num();
        if (!ValidAssets || TextureNotReady) return false;
        FActorSpawnParameters Spawn;
        Spawn.ObjectFlags |= RF_Transient;
        Spawn.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
        AActor* Actor = World->SpawnActor<AActor>(Spawn);
        if (!Actor) return false;
        TileActor = Actor;
        TileMaterials.Reset();
        TileWeight = 0.f;
        Actor->SetActorHiddenInGame(true);
        Actor->SetActorEnableCollision(false);
        auto* Root = NewObject<USceneComponent>(Actor, NAME_None, RF_Transient);
        Actor->AddInstanceComponent(Root);
        Actor->SetRootComponent(Root);
        Root->RegisterComponent();
        for (const FPlanTile& Tile : Tiles)
        {
            auto* Component = NewObject<UStaticMeshComponent>(Actor, NAME_None, RF_Transient);
            auto* Material = UMaterialInstanceDynamic::Create(CastChecked<UMaterialInterface>(Tile.Material.ResolveObject()), Actor);
            if (!Material) { RemoveTiles(); return false; }
            Material->SetScalarParameterValue(PlanProxyBlendParameter, 0.f);
            Component->SetupAttachment(Root);
            Component->SetStaticMesh(CastChecked<UStaticMesh>(Tile.Mesh.ResolveObject()));
            Component->SetMaterial(0, Material);
            Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            Component->SetGenerateOverlapEvents(false);
            Component->SetCanEverAffectNavigation(false);
            Component->SetCastShadow(false);
            Component->SetReceivesDecals(true);
            Component->SetRelativeTransform(FTransform(FQuat::Identity, Tile.Center, FVector(Tile.Size.X/100., Tile.Size.Y/100., 1.)));
            Actor->AddInstanceComponent(Component);
            Component->RegisterComponent();
            TileMaterials.Add(Material);
        }
        return true;
    }

    void SetTileWeight(float Weight)
    {
        if (Weight == TileWeight || !TileActor.IsValid()) return;
        TileWeight = Weight;
        for (const auto& Material : TileMaterials)
            if (Material.IsValid()) Material->SetScalarParameterValue(PlanProxyBlendParameter, Weight);
        TileActor->SetActorHiddenInGame(Weight <= 0);
    }

    void RestoreBasemap()
    {
        SetTileWeight(0.f);
        for (auto& Entry : Bindings)
            if (auto* C = Entry.Key.Get()) Entry.Value.Restore(*C);
    }
};

FGHSPlanProxy::FGHSPlanProxy(UWorld& World, int32 Method) : State(MakeUnique<FState>())
{
    State->World = &World;
    State->Method = Method;
    if (!State->ReadManifest()) return;
    State->Status = TEXT("loading");
    State->LevelHandle = World.OnLevelsChanged().AddLambda([this]{ State->Rescan = true; });
    State->SpawnHandle = World.AddOnActorSpawnedHandler(FOnActorSpawned::FDelegate::CreateLambda(
        [this](AActor* Actor){ State->NewActors.Add(Actor); }));
}

int32 FGHSPlanProxy::GetMethod() const { return State->Method; }

FGHSPlanProxy::~FGHSPlanProxy()
{
    if (UWorld* World = State->World.Get())
    {
        World->OnLevelsChanged().Remove(State->LevelHandle);
        World->RemoveOnActorSpawnedHandler(State->SpawnHandle);
    }
    for (auto& Entry : State->Bindings)
        if (auto* Component = Entry.Key.Get()) Entry.Value.Restore(*Component);
    State->RemoveTiles();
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
        for (auto It = S.Candidates.CreateIterator(); It; ++It)
        {
            FHISM* Component = It->Get();
            if (!Component) { It.RemoveCurrent(); continue; }
            if (S.Bindings.Contains(*It)) continue;
            FBinding Binding;
            if (S.Prepare(*Component, Binding)) S.Bindings.Add(*It, MoveTemp(Binding));
        }
        if (S.Method == 2) S.CompleteSet = S.AllSourcesBound();
    }
    if (S.Method == 2)
    {
        if (!S.CanShowTiles())
        {
            S.RestoreBasemap();
            S.Status = S.CompleteSet ? TEXT("sourcesHidden") : TEXT("waitingForSources");
            // Drop stale bindings while the tile layer is off; fresh MIDs/meshes
            // can arrive as inventory reinitializes on a streamed warehouse.
            for (auto It = S.Bindings.CreateIterator(); It; ++It)
                if (!It.Key().IsValid() || !It.Value().Matches(*It.Key().Get()))
                {
                    It.RemoveCurrent();
                    S.CompleteSet = false;
                }
            return;
        }
        if ((S.Target > 0.f || S.TileWeight > 0.f) && !S.PrepareTiles())
        {
            S.RestoreBasemap();
            S.Status = TEXT("tilesUnavailable");
            return;
        }
    }
    bool Failed = false;
    const float GroupWeight = S.Method == 2 ? FMath::FInterpConstantTo(S.TileWeight, S.Target, DeltaSeconds, 1.f / .18f) : S.Target;
    // The baked image represents every rack at once. Use one transition clock
    // even when additional components finish initialization during a zoom.
    const float GroupDelta = S.Method == 2 ? .18f : DeltaSeconds;
    for (auto It = S.Bindings.CreateIterator(); It; ++It)
    {
        FHISM* Component = It.Key().Get();
        if (Component && It.Value().Update(*Component, GroupWeight, GroupDelta, Sync, S.Switches)) continue;
        if (Component) It.Value().Restore(*Component);
        It.RemoveCurrent();
        Failed = true;
    }
    if (S.Method == 2)
    {
        if (Failed)
        {
            S.CompleteSet = false;
            S.RestoreBasemap();
            S.Status = TEXT("waitingForSources");
        }
        else S.SetTileWeight(GroupWeight);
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
    return FString::Printf(TEXT("{\"active\":true,\"method\":%d,\"status\":\"%s\",\"tileCount\":%d,\"tileWeight\":%.4f,\"textures\":%d,\"textureMinMips\":%d,\"textureMinWidth\":%d,\"textureMinResidentMips\":%d,\"textureNotReady\":%d,\"firstTextureProblem\":\"%s\",\"cmPerPixel\":%.4f,\"target\":%.4f,\"weight\":%.4f,\"candidates\":%d,\"near\":%d,\"blend\":%d,\"simple\":%d,\"switches\":%d}"),
        State->Method, *State->Status, State->TileMaterials.Num(), State->TileWeight, State->Textures, State->TextureMinMips, State->TextureMinWidth,
        State->TextureMinResidentMips, State->TextureNotReady, *State->FirstTextureProblem.ReplaceCharWithEscapedChar(), State->Scale, State->Target, Weight,
        State->Candidates.Num(), Near, Blend, Simple, State->Switches);
}

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSPlanProxyScaleTest, "Test.GHS.PlanProxy.ScaleAndRestore",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FGHSPlanProxyScaleTest::RunTest(const FString& Parameters)
{
    TestTrue(TEXT("Inventory readiness is required by default"), FMeshPair{}.RequiresInventory);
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

    auto* LiveInventory = UMaterialInstanceDynamic::Create(Slot.Original.Get(), GetTransientPackage());
    Component->SetMaterial(0, LiveInventory);
    Slot.Fade.Reset();
    Slot.Original.Reset(LiveInventory);
    Slot.HadOverride = true;
    TestTrue(TEXT("Basemap transition with a live slot"), Binding.Update(*Component, .5f, .2f, false, Switches));
    TestTrue(TEXT("Transition keeps actual inventory MID"), Component->GetMaterial(0) == LiveInventory);
    TestTrue(TEXT("Basemap high mode with a live slot"), Binding.Update(*Component, 1.f, .2f, true, Switches));
    TestTrue(TEXT("High mode keeps actual inventory MID"), Component->GetMaterial(0) == LiveInventory);
    Binding.Restore(*Component);
    TestTrue(TEXT("Original inventory MID after leaving plan"), Component->GetMaterial(0) == LiveInventory);

    TSharedPtr<FJsonObject> TileRow;
    const FString TileText = TEXT("{\"material\":\"/Game/Test/Tile\",\"center\":[3,4,5],\"size\":[600,400]}");
    if (!TestTrue(TEXT("Tile fixture"), FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(TileText), TileRow) && TileRow.IsValid())) return false;
    FPlanTile Tile;
    TestTrue(TEXT("Shared plane for a tile"), ReadTile(*TileRow, TEXT("/Engine/BasicShapes/Plane.Plane"), Tile));
    TestTrue(TEXT("Tile center in world space"), Tile.Center.Equals(FVector(3,4,5)));
    TestTrue(TEXT("Tile size in centimeters"), Tile.Size.Equals(FVector2D(600,400)));
    TileRow->RemoveField(TEXT("size"));
    TestFalse(TEXT("Incomplete tile must fall back to original"), ReadTile(*TileRow, TEXT("/Engine/BasicShapes/Plane.Plane"), Tile));
    return true;
}
#endif
