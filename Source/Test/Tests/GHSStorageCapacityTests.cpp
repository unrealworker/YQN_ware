#if WITH_DEV_AUTOMATION_TESTS
#include "../GHSStorageCapacityComponent.h"
#include "GHSAutomationTestFlags.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "Components/HierarchicalInstancedStaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Dom/JsonObject.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "StaticMeshResources.h"
#include "TimerManager.h"
#include <limits>

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSStorageCapacityPermutation,
    "GHS.StorageCapacity.CompleteStableSlotsAndExactEndpoints",
    GHSAutomationTests::ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FGHSStorageCapacityPermutation::RunTest(const FString&)
{
    for(int32 Total:{25056,7530,776})
    {
        TSet<int32> Ranks;
        int32 DefaultVisible=0, OnePercentVisible=0;
        const float Default=Total==25056?.8f:1.f;
        for(int32 Slot=0;Slot<Total;++Slot)
        {
            Ranks.Add(GHSStorageCapacity::SlotRank(Slot,Total));
            if(GHSStorageCapacity::IsSlotVisible(Slot,Total,Default)) ++DefaultVisible;
            if(GHSStorageCapacity::IsSlotVisible(Slot,Total,.01f)) ++OnePercentVisible;
            if(GHSStorageCapacity::IsSlotVisible(Slot,Total,0.f)
                || !GHSStorageCapacity::IsSlotVisible(Slot,Total,1.f))
                AddError(TEXT("An endpoint exposed an empty slot or omitted a full slot"));
            if(GHSStorageCapacity::IsSlotVisible(Slot,Total,.15f)
                && !GHSStorageCapacity::IsSlotVisible(Slot,Total,.8f))
                AddError(TEXT("Capacity reversal changed the stable slot ordering"));
        }
        TestEqual(TEXT("Permutation visits every slot once"),Ranks.Num(),Total);
        TestEqual(TEXT("Default counts use full geometry"),DefaultVisible,Total==25056?20045:Total);
        TestEqual(TEXT("One percent rounds complete slots"),OnePercentVisible,FMath::RoundToInt(.01f*Total));
    }
    TestEqual(TEXT("First slot agrees with material"),GHSStorageCapacity::SlotRank(0,25056),17);
    TestEqual(TEXT("Second slot agrees with material"),GHSStorageCapacity::SlotRank(1,25056),114);
    TestFalse(TEXT("Invalid slot never visible"),GHSStorageCapacity::IsSlotVisible(-1,7530,1.f));
    TestEqual(TEXT("NaN preserves last usable value"),GHSStorageCapacity::ClampCapacity(std::numeric_limits<float>::quiet_NaN(),.8f),.8f);
    TestEqual(TEXT("Negative capacity clamps"),GHSStorageCapacity::ClampCapacity(-1.f,.8f),0.f);
    TestEqual(TEXT("Excess capacity clamps"),GHSStorageCapacity::ClampCapacity(2.f,.8f),1.f);
    return true;
}

namespace
{
TSharedPtr<FJsonObject> LoadCapacityFixture()
{
    FString Text;
    TSharedPtr<FJsonObject> Root;
    if(FFileHelper::LoadFileToString(Text,*(FPaths::ProjectContentDir()/TEXT("GHSTwinUI/data/storage-capacity.json"))))
        FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text),Root);
    return Root;
}

FString RackMeshPath(const FString& Name)
{
    return TEXT("/Game/GHSZcoolSmartFactory/StorageCapacity/Meshes/")+Name+TEXT(".")+Name;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSStorageCapacityLODs,
    "GHS.StorageCapacity.AllLODsKeepCompleteCargoAndSteel",
    GHSAutomationTests::ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FGHSStorageCapacityLODs::RunTest(const FString&)
{
    TArray<TSharedPtr<FJsonValue>> LODReport;
    auto Root=LoadCapacityFixture();
    if(!TestTrue(TEXT("Prepared rack definitions available"),Root.IsValid())) return false;
    int32 TestedRacks=0;
    for(const auto& Entry:Root->GetArrayField(TEXT("meshes")))
    {
        const auto Model=Entry->AsObject();
        if(Model->GetStringField(TEXT("kind"))!=TEXT("rack")) continue;
        const FString Name=Model->GetStringField(TEXT("name"));
        const int32 SlotCount=Model->GetArrayField(TEXT("slots")).Num();
        ++TestedRacks;
        UStaticMesh* Mesh=LoadObject<UStaticMesh>(nullptr,*RackMeshPath(Name));
        if(!TestNotNull(*Name,Mesh)) continue;
        const FStaticMeshRenderData* RenderData=Mesh->GetRenderData();
        if(!TestNotNull(TEXT("CPU-readable complete mesh"),RenderData)) continue;
        TestEqual(TEXT("Four distance LODs and the orthographic overview LOD"),RenderData->LODResources.Num(),5);
        TestEqual(TEXT("The overview LOD is reserved for the orthographic camera"), RenderData->ScreenSize[4].Default, 0.f);
        int32 LODIndex=0;
        for(const FStaticMeshLODResources& LOD:RenderData->LODResources)
        {
            const FString Context=FString::Printf(TEXT("%s LOD%d"),*Name,LODIndex);
            PushContext(Context);
            const auto& Vertices=LOD.VertexBuffers.StaticMeshVertexBuffer;
            if(!TestTrue(TEXT("Slot UV channel survives LOD reduction"),Vertices.GetNumTexCoords()>=2))
            { PopContext(); ++LODIndex; continue; }
            TSet<int32> CargoSlots;
            TSet<int32> PalletSlots;
            TSet<int32> BoxSlots;
            int32 SteelTriangles=0;
            int32 DetailSteelTriangles=0;
            bool bWholeFaces=true;
            for(const FStaticMeshSection& Section:LOD.Sections)
            {
                for(uint32 Triangle=0;Triangle<Section.NumTriangles;++Triangle)
                {
                    int32 First=INDEX_NONE;
                    for(uint32 Corner=0;Corner<3;++Corner)
                    {
                        const uint32 Vertex=LOD.IndexBuffer.GetIndex(Section.FirstIndex+Triangle*3+Corner);
                        const float Encoded=Vertices.GetVertexUV(Vertex,1).X;
                        const int32 Slot=FMath::RoundToInt(Encoded);
                        if(!FMath::IsNearlyEqual(Encoded,float(Slot),.001f) || (Corner>0 && Slot!=First)) bWholeFaces=false;
                        if(Corner==0) First=Slot;
                    }
                    if(First<0)
                    {
                        ++SteelTriangles;
                        if(Section.MaterialIndex==6) ++DetailSteelTriangles;
                        if(First!=-1 || (Section.MaterialIndex>=3 && Section.MaterialIndex<=5)) bWholeFaces=false;
                    }
                    else
                    {
                        CargoSlots.Add(First);
                        if(First>=SlotCount) bWholeFaces=false;
                        if(Section.MaterialIndex==3) PalletSlots.Add(First);
                        if(Section.MaterialIndex==4) BoxSlots.Add(First);
                    }
                    if(Section.MaterialIndex<3 && First!=-1) bWholeFaces=false;
                }
            }
            auto Row=MakeShared<FJsonObject>();
            Row->SetStringField(TEXT("mesh"),Name);
            Row->SetNumberField(TEXT("lod"),LODIndex);
            Row->SetNumberField(TEXT("triangles"),LOD.GetNumTriangles());
            Row->SetNumberField(TEXT("expected_slots"),SlotCount);
            Row->SetNumberField(TEXT("pallet_slots"),PalletSlots.Num());
            Row->SetNumberField(TEXT("box_slots"),BoxSlots.Num());
            Row->SetBoolField(TEXT("whole_faces"),bWholeFaces);
            TArray<TSharedPtr<FJsonValue>> MissingPallets;
            FString MissingText;
            for(int32 Slot=0;Slot<SlotCount;++Slot)
                if(!PalletSlots.Contains(Slot))
                {
                    MissingPallets.Add(MakeShared<FJsonValueNumber>(Slot));
                    MissingText+=FString::Printf(TEXT("%d,"),Slot);
                }
            Row->SetArrayField(TEXT("missing_pallet_slots"),MissingPallets);
#if WITH_EDITOR
            Row->SetNumberField(TEXT("percent_triangles"),Mesh->GetSourceModel(LODIndex).ReductionSettings.PercentTriangles);
#endif
            LODReport.Add(MakeShared<FJsonValueObject>(Row));
            AddInfo(FString::Printf(TEXT("%s: pallets=%d/%d boxes=%d/%d triangles=%d missing_pallets=[%s]"),
                *Context,PalletSlots.Num(),SlotCount,BoxSlots.Num(),SlotCount,LOD.GetNumTriangles(),*MissingText));
            TestTrue(TEXT("No LOD triangle crosses a visibility threshold"),bWholeFaces);
            TestEqual(TEXT("Each LOD retains every complete cargo slot"),CargoSlots.Num(),SlotCount);
            TestEqual(TEXT("Each LOD retains every complete pallet"),PalletSlots.Num(),SlotCount);
            TestEqual(TEXT("Each LOD retains boxes in every slot"),BoxSlots.Num(),SlotCount);
            TestTrue(TEXT("Frame remains at zero capacity"),SteelTriangles>0);
            if(LODIndex==0) TestTrue(TEXT("Structural adjustment slots sharing Detail material retain the steel sentinel"),DetailSteelTriangles>0);
            PopContext();
            ++LODIndex;
        }
    }
    TestTrue(TEXT("Verified prepared rack meshes"),TestedRacks>0);
    auto Report=MakeShared<FJsonObject>();
    Report->SetStringField(TEXT("owner"),TEXT("ghs-complete-storage-capacity-v1"));
    Report->SetArrayField(TEXT("lods"),LODReport);
    FString ReportJson;
    FJsonSerializer::Serialize(Report,TJsonWriterFactory<>::Create(&ReportJson));
    IFileManager::Get().MakeDirectory(*FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("SceneControls")),true);
    TestTrue(TEXT("Native LOD slot diagnostic saved"),FFileHelper::SaveStringToFile(ReportJson,
        *FPaths::Combine(FPaths::ProjectSavedDir(),TEXT("SceneControls/capacity-lod-slots.json"))));
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSStorageCapacityRuntime,
    "GHS.StorageCapacity.RuntimePickingAndSliderDoNotMutateInstances",
    GHSAutomationTests::ApplicationContextMask | EAutomationTestFlags::NonNullRHI | EAutomationTestFlags::ProductFilter)
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSStorageCapacityLive,"GHS.StorageCapacity.LiveMatchedPalletState",
    GHSAutomationTests::ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FGHSStorageCapacityLive::RunTest(const FString&)
{
    const FString Cad=TEXT("CAD_24_3F8838");
    const auto* Location=FGHSLocationInventory::Shared()->Find(Cad,1,1);
    if(!TestNotNull(TEXT("CAD24 WALL01 first pallet binding"),Location)) return false;
    UStaticMesh* Mesh=LoadObject<UStaticMesh>(nullptr,*RackMeshPath(TEXT("SM_GHS_V2Rack_CAD24_A1_Capacity")));
    if(!TestNotNull(TEXT("CAD24 A1 mesh available"),Mesh) || !GEngine) return false;
    UWorld* World=UWorld::CreateWorld(EWorldType::Game,false);
    if(!TestNotNull(TEXT("Isolated live inventory world"),World)) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    World->InitializeActorsForPlay(FURL());
    AActor* Owner=World->SpawnActor<AActor>();
    auto* Rack=NewObject<UHierarchicalInstancedStaticMeshComponent>(Owner);
    Rack->ComponentTags.Add(TEXT("GHSStorageGroup:GHS_Rack_CAD24_A1"));
    Rack->SetStaticMesh(Mesh);
    Owner->AddInstanceComponent(Rack);Rack->RegisterComponent();
    Rack->bAutoRebuildTreeOnInstanceChanges=false;
    // Registry index zero is the west end of WALL01. The other 44 transforms
    // intentionally have no CAD match and must retain their authored display.
    const FTransform Transform(FVector(-22378.9195,-5919.8792,0));
    Rack->AddInstance(Transform);
    for(int32 I=1;I<45;++I) Rack->AddInstance(FTransform(FVector(I*500.,0,0)));
    auto* Capacity=NewObject<UGHSStorageCapacityComponent>(Owner);
    Owner->AddInstanceComponent(Capacity);Capacity->RegisterComponent();
    TestTrue(TEXT("Initialize exact CAD instance"),Capacity->InitializeForWorld());

    auto Send=[&](const FString& Operation,const FString& Code,int32 Quantity,int32 Second,bool bMalformedTail=false,const TCHAR* Source=TEXT("adb"))
    {
        const auto Stock=MakeShared<FJsonObject>();
        Stock->SetNumberField(TEXT("inventory_record_count"),1);Stock->SetNumberField(TEXT("quantity"),Quantity);
        const auto Row=Operation==TEXT("detail")?Stock:MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("location_id"),Location->Id);Row->SetStringField(TEXT("location_code"),Code);
        FJsonObject Data;
        Data.SetStringField(TEXT("warehouse_id"),TEXT("108"));Data.SetStringField(TEXT("source_mode"),Source);
        Data.SetStringField(TEXT("source_read_at_utc"),FString::Printf(TEXT("2026-11-30T10:00:%02dZ"),Second));
        if(Operation==TEXT("detail")) Data.SetObjectField(TEXT("inventory"),Row);
        else
        {
            Row->SetObjectField(TEXT("inventory"),Stock);
            TArray<TSharedPtr<FJsonValue>> Rows={MakeShared<FJsonValueObject>(Row)};
            if(bMalformedTail) Rows.Add(MakeShared<FJsonValueObject>(MakeShared<FJsonObject>()));
            Data.SetArrayField(TEXT("locations"),Rows);
        }
        return Capacity->ApplyLiveInventory(Operation,Data);
    };
    int32 Slot=INDEX_NONE; FBox Bounds(ForceInit);
    auto CanReplay=[&](){return Capacity->ResolveReplaySlot(Rack,0,Cad,1,1,Location->Id,Location->Code,Slot,Bounds);};
    const FVector Pick=Transform.TransformPosition(FVector(-122.,0.,80.));
    auto CanHit=[&](){return Capacity->IsStorageHitVisible(Rack,0,Pick);};
    TestTrue(TEXT("A recorded source can be reconstructed before a WMS read"),CanReplay());
    TestFalse(TEXT("Playback eligibility cannot seed cargo in the live scene"),CanHit());
    TestEqual(TEXT("Initial occupancy is unknown"),int32(Capacity->EffectiveInventoryState(*Location)),int32(EGHSInventoryState::Unknown));
    TestFalse(TEXT("A malformed trailing row rejects the entire page"),Send(TEXT("page"),Location->Code,12,2,true));
    TestFalse(TEXT("An unrecognized source cannot seed inventory"),Send(TEXT("detail"),Location->Code,12,2,false,TEXT("sample")));
    TestFalse(TEXT("No earlier row is applied on rejection"),CanHit());
    TestTrue(TEXT("A valid retry can apply despite the rejected page timestamp"),Send(TEXT("detail"),Location->Code,12,1));
    TestTrue(TEXT("Occupied source can be replayed or selected"),CanReplay() && CanHit());
    const auto Initial=Rack->PerInstanceSMCustomData;
    Send(TEXT("page"),Location->Code.ToLower(),0,2);
    TestTrue(TEXT("Mismatched spelling never changes the pallet"),Rack->PerInstanceSMCustomData==Initial);
    TestTrue(TEXT("An ODPS page updates the bound slot"),Send(TEXT("page"),Location->Code,0,3,false,TEXT("odps")));
    TestTrue(TEXT("Historical pallet can be reconstructed at a presently empty slot"),CanReplay());
    TestFalse(TEXT("Cargo disappears from picking"),CanHit());
    Send(TEXT("detail"),Location->Code,12,2);
    TestFalse(TEXT("Older detail cannot overwrite a newer page"),CanHit());
    Capacity->VerifyInventoryInstance(Rack,0,Transform);
    TestFalse(TEXT("Transform audit retains the live state"),CanHit());
    TestTrue(TEXT("An ODPS detail updates the bound slot"),Send(TEXT("detail"),Location->Code,12,4,false,TEXT("odps")));
    TestTrue(TEXT("Refilled source becomes visible and stays replayable"),CanHit() && CanReplay());
    TestTrue(TEXT("Replay can hide this exact cargo"),Capacity->SetReplaySlotHidden(Rack,0,Slot,true));
    Send(TEXT("detail"),Location->Code,0,5);
    Send(TEXT("page"),Location->Code,2,6);
    TestFalse(TEXT("An intervening update cannot duplicate the replay pallet"),CanHit());
    Capacity->SetReplaySlotHidden(Rack,0,Slot,false);
    TestTrue(TEXT("Replay cleanup restores the current live material mask"),CanHit() && Rack->PerInstanceSMCustomData==Initial);
    Send(TEXT("detail"),Location->Code,0,7);
    TestEqual(TEXT("This world remembers the query before reset"),int32(Capacity->EffectiveInventoryState(*Location)),int32(EGHSInventoryState::Empty));
    Capacity->ResetForWorld();
    TestEqual(TEXT("Per-world overrides cleared"),int32(Capacity->EffectiveInventoryState(*Location)),int32(Location->State));
    GEngine->DestroyWorldContext(World);World->DestroyWorld(false);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSFloorZoneCargo,"GHS.StorageCapacity.FloorZonePallets",
    GHSAutomationTests::ApplicationContextMask | EAutomationTestFlags::ProductFilter)
bool FGHSFloorZoneCargo::RunTest(const FString&)
{
    const FString KnownCode=TEXT("GHS-G01-01"),DynamicCode=TEXT("GHS-G01-46"),KnownId=TEXT("4403106");
    const auto& Definitions=FGHSLocationInventory::Shared()->GetFloorZones();
    if(!TestTrue(TEXT("Known and unbound physical CAD zones exist"),Definitions.Contains(KnownCode) && Definitions.Contains(DynamicCode))) return false;
    TestEqual(TEXT("First zone exact WMS ID"),Definitions[KnownCode].LocationId,KnownId);
    TestTrue(TEXT("Dynamic zone has no preset ID"),Definitions[DynamicCode].LocationId.IsEmpty());
    TestEqual(TEXT("Every physical pallet in the first CAD zone"),Definitions[KnownCode].CadIds.Num(),17);
    UStaticMesh* Mesh=LoadObject<UStaticMesh>(nullptr,TEXT("/Game/GHSZcoolSmartFactory/DoublePallet/Meshes/SM_GHS_Presentation_CargoMid.SM_GHS_Presentation_CargoMid"));
    if(!TestNotNull(TEXT("Physical two-tier pallet mesh"),Mesh) || !GEngine) return false;
    UWorld* World=UWorld::CreateWorld(EWorldType::Game,false);
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    World->InitializeActorsForPlay(FURL());
    AActor* Owner=World->SpawnActor<AActor>();
    auto* Floor=NewObject<UInstancedStaticMeshComponent>(Owner);
    Owner->AddInstanceComponent(Floor);
    Floor->SetStaticMesh(Mesh);
    Floor->ComponentTags.Add(TEXT("GHSStorageGroup:GHS_CAD_PalletCargo"));
    const TCHAR* Materials[]={TEXT("Cobalt"),TEXT("Cargo"),TEXT("CargoSeam")};
    for(int32 I=0;I<3;++I)
    {
        const FString Name=FString(TEXT("M_Capacity_Floor_M_Zcool_"))+Materials[I];
        Floor->SetMaterial(I,LoadObject<UMaterialInterface>(nullptr,*(TEXT("/Game/GHSZcoolSmartFactory/CAD24/Materials/")+Name+TEXT(".")+Name)));
    }
    Floor->RegisterComponent();
    const FTransform Known(FRotator(0,-180,0),FVector(-3948.6649,1697.5808,1.2),FVector(1.016,1.016,1));
    const FTransform Dynamic(FRotator(0,-180,0),FVector(-3948.6649,-5183.2792,1.2),FVector(1.016,1.016,1));
    FTransform Neighbor=Known;
    Neighbor.AddToTranslation(FVector(121.92,0,0));
    FString SceneText;
    TSharedPtr<FJsonObject> Scene;
    FFileHelper::LoadFileToString(SceneText,*(FPaths::ProjectContentDir()/TEXT("GHSTwinUI/data/scene-bindings.json")));
    FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(SceneText),Scene);
    TArray<int32> KnownInstances;
    for(const auto& Group:Scene->GetArrayField(TEXT("groups")))
    {
        const auto Row=Group->AsObject();
        if(Row->GetStringField(TEXT("mesh"))!=Mesh->GetName()) continue;
        for(const auto& Item:Row->GetArrayField(TEXT("instances")))
        {
            const auto Pallet=Item->AsObject();
            const auto& Pos=Pallet->GetArrayField(TEXT("position_m"));
            const auto& Scale=Pallet->GetArrayField(TEXT("scale"));
            const int32 I=Floor->AddInstance(FTransform(FRotator(0,-Pallet->GetNumberField(TEXT("rotation_deg")),0),
                FVector(Pos[0]->AsNumber()*100,-Pos[1]->AsNumber()*100,Pos[2]->AsNumber()*100),
                FVector(Scale[0]->AsNumber(),Scale[1]->AsNumber(),Scale[2]->AsNumber())));
            if(Pallet->GetStringField(TEXT("zone_code"))==KnownCode) KnownInstances.Add(I);
        }
    }
    auto* Capacity=NewObject<UGHSStorageCapacityComponent>(Owner);
    Owner->AddInstanceComponent(Capacity);Capacity->RegisterComponent();
    TestTrue(TEXT("Floor component ready"),Capacity->InitializeForWorld());
    auto Send=[&](const FString& Code,const FString& Id,const FString& Area,int Quantity,int Second,bool bPage)
    {
        auto Stock=MakeShared<FJsonObject>();
        Stock->SetNumberField(TEXT("inventory_record_count"),1);
        if(Quantity<0) Stock->SetField(TEXT("quantity"),MakeShared<FJsonValueNull>());
        else Stock->SetNumberField(TEXT("quantity"),Quantity);
        auto Row=bPage?MakeShared<FJsonObject>():Stock;
        Row->SetStringField(TEXT("location_id"),Id);Row->SetStringField(TEXT("location_code"),Code);Row->SetStringField(TEXT("warehouse_area_id"),Area);
        FJsonObject Data;
        Data.SetStringField(TEXT("warehouse_id"),TEXT("108"));Data.SetStringField(TEXT("source_mode"),TEXT("adb"));
        Data.SetStringField(TEXT("source_read_at_utc"),FString::Printf(TEXT("2026-12-01T00:00:%02dZ"),Second));
        if(bPage)
        {
            Row->SetObjectField(TEXT("inventory"),Stock);
            Data.SetArrayField(TEXT("locations"),{MakeShared<FJsonValueObject>(Row)});
        }
        else Data.SetObjectField(TEXT("inventory"),Row);
        TestTrue(TEXT("Well-formed observation applied"),Capacity->ApplyLiveInventory(bPage?TEXT("page"):TEXT("detail"),Data));
    };
    auto Shown=[&](int32 I){return Capacity->ShowsFloorZoneCargo(Floor,I);};
    Send(KnownCode,TEXT("9000001"),TEXT("513"),1,1,true);
    Send(KnownCode,KnownId,TEXT("514"),1,1,false);
    TestFalse(TEXT("Wrong area and wrong preset identity produce no cargo"),Shown(45));
    Send(KnownCode,KnownId,TEXT("513"),999,2,true);
    for(int32 I:KnownInstances) TestTrue(TEXT("Every same-zone pallet shows area cargo"),Shown(I));
    TestFalse(TEXT("Separate zone has not received any quantity"),Shown(0));
    TestTrue(TEXT("Occupied marker is pickable above its pallet"),Capacity->IsStorageHitVisible(Floor,45,Known.TransformPosition(FVector(0,0,90))));
    TestEqual(TEXT("Physical instance receives occupied bit"),Floor->PerInstanceSMCustomData[45*Floor->NumCustomDataFloats+1],1.f);
    TestEqual(TEXT("Adjacent same-zone pallet has its own cargo bit"),Floor->PerInstanceSMCustomData[91*Floor->NumCustomDataFloats+1],1.f);
    TestTrue(TEXT("Neighbor cargo is pickable"),Capacity->IsStorageHitVisible(Floor,91,Neighbor.TransformPosition(FVector(0,0,110))));
    TSharedPtr<FJsonObject> Report;FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Capacity->GetReportJson()),Report);
    TestTrue(TEXT("Area stock is excluded from exact occupied slots"),Report && Report->GetIntegerField(TEXT("inventory_occupied_slots"))==0
        && Report->GetIntegerField(TEXT("floor_zone_visible_groups"))==1 && Report->GetIntegerField(TEXT("floor_zone_visible_pallets"))==17
        && Report->GetIntegerField(TEXT("floor_visible_pallets"))==17 && Report->GetIntegerField(TEXT("floor_visible_groups"))==0);
    Send(KnownCode,KnownId,TEXT("513"),0,1,false);
    TestTrue(TEXT("Older page or detail cannot remove cargo"),Shown(45));
    FTransform Hidden=Known;Hidden.SetScale3D(FVector::ZeroVector);
    Floor->UpdateInstanceTransform(45,Hidden);
    Capacity->VerifyInventoryInstance(Floor,45,Hidden);
    TestFalse(TEXT("Replay collapse hides marker"),Shown(45));
    TestTrue(TEXT("Replay collapse leaves neighboring cargo visible"),Shown(91));
    Floor->UpdateInstanceTransform(45,Known);
    Capacity->VerifyInventoryInstance(Floor,45,Known);
    TestTrue(TEXT("Restored replay source shows latest state"),Shown(45));
    Send(KnownCode,KnownId,TEXT("513"),0,3,false);
    for(int32 I:KnownInstances) TestFalse(TEXT("Confirmed zero clears all zone pallets"),Shown(I));
    TestTrue(TEXT("Empty zone retains lower deck"),Capacity->IsStorageHitVisible(Floor,45,Known.TransformPosition(FVector(0,0,12))));
    Send(TEXT("OTHER"),TEXT("800001"),TEXT("513"),1,4,true);
    Send(DynamicCode,TEXT("800001"),TEXT("513"),1,3,false);
    TestFalse(TEXT("Old newly matching identity cannot supersede a more recent other code"),Shown(0));
    Send(DynamicCode,TEXT("800001"),TEXT("513"),1,5,false);
    TestTrue(TEXT("Previously unbound code can use exact live area match"),Shown(0));
    TestFalse(TEXT("A different occupied area cannot repopulate the empty zone"),Shown(91));
    Send(DynamicCode,TEXT("800002"),TEXT("513"),1,6,true);
    TestFalse(TEXT("Ambiguous matching IDs clear zone graphics"),Shown(0));
    Send(TEXT("OTHER"),TEXT("800002"),TEXT("513"),1,7,true);
    TestTrue(TEXT("Corrected identity resolves the ambiguity"),Shown(0));
    Send(DynamicCode,TEXT("800001"),TEXT("513"),-1,8,false);
    TestFalse(TEXT("Latest unknown clears prior cargo"),Shown(0));
    Capacity->ResetForWorld();
    GEngine->DestroyWorldContext(World);World->DestroyWorld(false);
    return true;
}

bool FGHSStorageCapacityRuntime::RunTest(const FString&)
{
    auto Root=LoadCapacityFixture();
    if(!TestTrue(TEXT("Prepared storage fixture available"),Root.IsValid())) return false;
    TSharedPtr<FJsonObject> Group;
    for(const auto& Entry:Root->GetArrayField(TEXT("groups")))
    {
        const auto Row=Entry->AsObject();
        if(Row->GetStringField(TEXT("kind"))==TEXT("rack") &&
            (!Group || Row->GetIntegerField(TEXT("count"))<Group->GetIntegerField(TEXT("count")))) Group=Row;
    }
    if(!TestTrue(TEXT("Prepared rack group found"),Group.IsValid())) return false;
    const FString Name=Group->GetStringField(TEXT("mesh"));
    const int32 Count=Group->GetIntegerField(TEXT("count"));
    FVector CargoCenter=FVector::ZeroVector;
    bool bFoundSlot=false;
    for(const auto& Entry:Root->GetArrayField(TEXT("meshes")))
    {
        const auto Row=Entry->AsObject();
        if(Row->GetStringField(TEXT("name"))!=Name) continue;
        const auto& Slots=Row->GetArrayField(TEXT("slots"));
        if(Slots.IsEmpty()) break;
        const auto Slot=Slots[0]->AsObject();
        const auto& Low=Slot->GetArrayField(TEXT("min_cm"));
        const auto& High=Slot->GetArrayField(TEXT("max_cm"));
        for(int32 Axis=0;Axis<3;++Axis) CargoCenter[Axis]=(Low[Axis]->AsNumber()+High[Axis]->AsNumber())*.5;
        bFoundSlot=true;
        break;
    }
    if(!TestTrue(TEXT("Physical cargo bounds found"),bFoundSlot)) return false;
    UWorld* World=UWorld::CreateWorld(EWorldType::Game,false);
    if(!TestNotNull(TEXT("Fixture world"),World) || !GEngine) return false;
    GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
    World->InitializeActorsForPlay(FURL());
    AActor* Owner=World->SpawnActor<AActor>();
    auto* Instances=NewObject<UHierarchicalInstancedStaticMeshComponent>(Owner);
    Owner->AddInstanceComponent(Instances);
    Instances->bAutoRebuildTreeOnInstanceChanges=false;
    Instances->ComponentTags.Add(FName(TEXT("GHSStorageGroup:")+Group->GetStringField(TEXT("actor"))));
    auto* Mesh=LoadObject<UStaticMesh>(nullptr,*RackMeshPath(Name));
    if(!TestNotNull(TEXT("Prepared full rack"),Mesh))
    { GEngine->DestroyWorldContext(World); World->DestroyWorld(false); return false; }
    Instances->SetStaticMesh(Mesh);
    Instances->ShadowCacheInvalidationBehavior=EShadowCacheInvalidationBehavior::Always;
    Instances->RegisterComponent();
    const FTransform First(FRotator(0,37,0),FVector(400,-600,170),FVector(1.2,.8,1.1));
    for(int32 Index=0;Index<Count;++Index)
    {
        FTransform Transform=First;
        Transform.AddToTranslation(FVector(Index*2000,0,0));
        Instances->AddInstance(Transform);
    }
    Instances->BuildTreeIfOutdated(false,true);
    auto* Capacity=NewObject<UGHSStorageCapacityComponent>(Owner);
    Owner->AddInstanceComponent(Capacity);
    Capacity->RegisterComponent();
    TestTrue(TEXT("Prepared component initialized"),Capacity->InitializeForWorld());
    Owner->DispatchBeginPlay();
    TestTrue(TEXT("Static cargo uses automatic shadow invalidation during play"),
        Instances->ShadowCacheInvalidationBehavior==EShadowCacheInvalidationBehavior::Auto);
    auto* Cargo=Cast<UMaterialInstanceDynamic>(Instances->GetMaterial(4));
    TestNotNull(TEXT("Full cargo receives a MID"),Cargo);
    UMaterialInterface* Steel=Instances->GetMaterial(0);
    const auto CustomData=Instances->PerInstanceSMCustomData;
    const FVector CargoPoint=First.TransformPosition(CargoCenter);
    const FVector FramePoint=First.TransformPosition(Mesh->GetBoundingBox().Min);
    World->SendAllEndOfFrameUpdates();
    TestTrue(TEXT("Fixture has a render state for shadow refresh assertions"),Instances->IsRenderStateCreated());
    TestFalse(TEXT("Initialization render changes were consumed"),Instances->IsRenderStateDirty());
    Capacity->SetCapacity(1,1);
    TestFalse(TEXT("Legacy display ratios cannot introduce cargo"),Capacity->IsStorageHitVisible(Instances,0,CargoPoint));
    TestTrue(TEXT("The retained rack frame remains pickable"),Capacity->IsStorageHitVisible(Instances,0,FramePoint));
    TestFalse(TEXT("A display ratio cannot invalidate the rack"),Instances->IsRenderStateDirty());
    TestTrue(TEXT("Ratios preserve per-instance masks"),Instances->PerInstanceSMCustomData==CustomData);
    TestTrue(TEXT("Steel and cargo retain their materials"),Steel==Instances->GetMaterial(0) && Cargo==Instances->GetMaterial(4));
    float Fallback=-1;
    TestTrue(TEXT("Unobserved slots have no cargo in the material"),Cargo && Cargo->GetScalarParameterValue(FMaterialParameterInfo(TEXT("StorageCapacity")),Fallback) && Fallback==0);
    TSharedPtr<FJsonObject> Report;
    FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Capacity->GetReportJson()),Report);
    TestTrue(TEXT("Unobserved slots contribute no visible cargo or confirmed empties"),Report.IsValid()
        && Report->GetIntegerField(TEXT("rack_visible_slots"))==0 && Report->GetIntegerField(TEXT("inventory_empty_slots"))==0);
    Capacity->SetStorageVisible(false);
    TestFalse(TEXT("Hidden racks cannot be picked"),Capacity->IsStorageHitVisible(Instances,0,FramePoint));
    Capacity->SetStorageVisible(true);
    FTransform Restored;Instances->GetInstanceTransform(0,Restored,false);
    TestTrue(TEXT("CAD instance transform remains intact"),First.Equals(Restored,.0001));
    Capacity->ResetForWorld();
    TestTrue(TEXT("Restores original material and shadow policy"),Instances->GetMaterial(4)==Mesh->GetMaterial(4)
        && Instances->ShadowCacheInvalidationBehavior==EShadowCacheInvalidationBehavior::Always);
    GEngine->DestroyWorldContext(World);
    World->DestroyWorld(false);
    return true;
}
#endif
