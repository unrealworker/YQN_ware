#include "../WarehouseLocationSnapshot.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "GHSAutomationTestFlags.h"
#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"
#include "Misc/CommandLine.h"
#include "Misc/ScopeExit.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWarehouseSceneSnapshotTest, "GHS.Inventory.Live.FullWarehouseSnapshot",
    GHSAutomationTests::ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FWarehouseSceneSnapshotTest::RunTest(const FString&)
{
    auto Read = [](const FString& Rows, const FString& Cursor = TEXT("null"))
    {
        const FString Json = TEXT("{\"warehouse_id\":\"108\",\"source_read_at_utc\":\"2026-12-04T00:00:00Z\",\"locations\":[") +
            Rows + TEXT("],\"next_after_location_id\":") + Cursor + TEXT("}");
        FTCHARToUTF8 Bytes(*Json);
        return WarehouseLocationSnapshot::Parse(
            MakeArrayView(reinterpret_cast<const uint8*>(Bytes.Get()), Bytes.Length()), TEXT("108"));
    };
    const FString Row = TEXT("{\"location_id\":\"9007199254740993\",\"location_code\":\"G-01\",\"warehouse_area_id\":\"513\",")
        TEXT("\"ignored\":{\"inventory\":[false]},\"inventory\":{\"quantity\":3,\"inventory_record_count\":1}}");
    const auto Parsed = Read(Row + TEXT(",") + Row);
    if (!TestTrue(TEXT("Identical source rows coalesce"), Parsed.Snapshot && Parsed.Snapshot->Locations.Num() == 1)) return false;
    const auto* Found = Parsed.Snapshot->FindByCode(TEXT("g-01"));
    TestTrue(TEXT("Code and exact large ID resolve the same stock"), Found &&
        Found == Parsed.Snapshot->FindById(TEXT("9007199254740993")) && Found->State == EGHSInventoryState::Occupied &&
        Found->Quantity.Get(-1) == 3 && Found->AreaId == TEXT("513"));
    const auto SharedCode = Read(Row + TEXT(",") + Row.Replace(TEXT("9007199254740993"), TEXT("2")));
    TestTrue(TEXT("Ambiguous code leaves both IDs independently addressable"), SharedCode.Snapshot &&
        SharedCode.Snapshot->FindById(TEXT("2")) && !SharedCode.Snapshot->FindByCode(TEXT("G-01")));
    TestFalse(TEXT("Conflicting duplicate ID invalidates the whole response"),
        Read(Row + TEXT(",") + Row.Replace(TEXT("G-01"), TEXT("G-02"))).Snapshot.IsValid());
    TestFalse(TEXT("Reject unfinished cursor"), Read(Row, TEXT("\"9007199254740993\"")).Snapshot.IsValid());
    TestFalse(TEXT("Reject malformed trailing row"), Read(Row + TEXT(",false")).Snapshot.IsValid());
    TestFalse(TEXT("Reject rows without stock evidence"), Read(Row.Replace(TEXT("inventory_record_count"), TEXT("ignore"))).Snapshot.IsValid());
    const auto Unknown = Read(Row.Replace(TEXT("\"quantity\":3"), TEXT("\"quantity\":null")));
    TestTrue(TEXT("Null quantity with stock records stays unknown"), Unknown.Snapshot &&
        Unknown.Snapshot->Locations[0].State == EGHSInventoryState::Unknown);
    const auto Empty = Read(Row.Replace(TEXT("\"quantity\":3"), TEXT("\"quantity\":null"))
        .Replace(TEXT("count\":1"), TEXT("count\":0")));
    TestTrue(TEXT("No stock records and null quantity is empty"),
        Empty.Snapshot && Empty.Snapshot->Locations[0].State == EGHSInventoryState::Empty);
    TestTrue(TEXT("A complete empty warehouse is valid"), Read(TEXT("")).Snapshot.IsValid());
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWarehouseInventoryCacheTest, "GHS.Inventory.Live.DiskSnapshotPages",
    GHSAutomationTests::ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FWarehouseInventoryCacheTest::RunTest(const FString&)
{
    const FString Directory=FPaths::ProjectSavedDir()/TEXT("Automation/InventoryCache")/FGuid::NewGuid().ToString();
    IFileManager::Get().MakeDirectory(*Directory,true);
    ON_SCOPE_EXIT { IFileManager::Get().DeleteDirectory(*Directory,false,true); };
    FString Body=TEXT("{\"warehouse_id\":\"108\",\"source_read_at_utc\":\"2026-12-04T00:00:00Z\",")
        TEXT("\"source_mode\":\"odps\",\"source_partition\":\"20261203\",\"freshness_status\":\"unverified\",\"complete_through_utc\":null,")
        TEXT("\"locations\":[{\"location_id\":\"9007199254740993\",\"location_code\":\"箱货\",\"location_layer\":4,\"inventory\":{\"quantity\":5,\"inventory_record_count\":1}},")
        TEXT("{\"location_id\":\"2\",\"location_code\":\"G-02\",\"inventory\":{\"quantity\":0,\"inventory_record_count\":0}}],\"next_after_location_id\":null}");
    Body.ReplaceInline(TEXT("\"inventory_record_count\":"),TEXT("\"sku_count\":0,\"available_quantity\":0,\"freeze_quantity\":0,\"allocation_quantity\":0,")
        TEXT("\"wait_move_in_quantity\":0,\"wait_move_out_quantity\":0,\"inventory_updated_at_utc8\":null,\"inventory_record_count\":"));
    auto Save=[&](const FString& Name,const FString& Text){return FFileHelper::SaveStringToFile(Text,*(Directory/Name),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);};
    Save(TEXT("2.snapshot"),Body.Replace(TEXT("source_mode"),TEXT("absent_mode")));
    Save(TEXT("3.snapshot"),Body.Replace(TEXT("sku_count"),TEXT("absent_sku")));
    Save(TEXT("4.snapshot"),TEXT("{"));
    TestFalse(TEXT("Partial cache cannot supply pages"),WarehouseLocationSnapshot::LoadCached(Directory,TEXT("108")).Snapshot.IsValid());
    Save(TEXT("1.snapshot"),Body);
    auto Read=WarehouseLocationSnapshot::LoadCached(Directory,TEXT("108"));
    if (!TestTrue(TEXT("Last good response survives corrupt newer cache"),Read.Snapshot.IsValid())) return false;
    TestFalse(TEXT("Foreign warehouse data cannot satisfy a cache read"),WarehouseLocationSnapshot::LoadCached(Directory,TEXT("66")).Snapshot.IsValid());
    auto First=Read.Snapshot->Page(TEXT("0"),1);
    auto Next=Read.Snapshot->Page(TEXT("2"),1);
    if (!TestTrue(TEXT("Both page slices available"),First && Next)) return false;
    TestEqual(TEXT("Cursor ordered numerically"), First->GetStringField(TEXT("next_after_location_id")), FString(TEXT("2")));
    const auto Row=Next->GetArrayField(TEXT("locations"))[0]->AsObject();
    TestEqual(TEXT("ID preserved exactly"),Row->GetStringField(TEXT("location_id")),FString(TEXT("9007199254740993")));
    TestEqual(TEXT("Raw UTF8 row was restored"),Row->GetStringField(TEXT("location_code")),FString(TEXT("箱货")));
    TestEqual(TEXT("Scope metadata preserved"),Next->GetStringField(TEXT("source_partition")),FString(TEXT("20261203")));
    TestTrue(TEXT("Last page ends"),Next->HasTypedField<EJson::Null>(TEXT("next_after_location_id")));
    TestEqual(TEXT("Full original location fields returned"),Row->GetNumberField(TEXT("location_layer")),4.0);
    const auto CachedLocation=Read.Snapshot->Location(TEXT("9007199254740993"));
    if (!TestTrue(TEXT("Exact location can be read without a page cursor"),CachedLocation.IsValid())) return false;
    const auto CachedRow=CachedLocation->GetObjectField(TEXT("location"));
    TestEqual(TEXT("Single location retains large ID"),CachedRow->GetStringField(TEXT("location_id")),FString(TEXT("9007199254740993")));
    TestEqual(TEXT("Single location retains coordinates"),CachedRow->GetNumberField(TEXT("location_layer")),4.0);
    TestEqual(TEXT("Single location retains stock totals"),CachedRow->GetObjectField(TEXT("inventory"))->GetNumberField(TEXT("quantity")),5.0);
    TestFalse(TEXT("Cached totals never invent item details"),CachedRow->HasField(TEXT("items")));
    TestEqual(TEXT("Single location retains source identity"),CachedLocation->GetStringField(TEXT("source_partition")),FString(TEXT("20261203")));
    TestFalse(TEXT("Single location is not a paginated result"),CachedLocation->HasField(TEXT("next_after_location_id")));
    TestFalse(TEXT("Unknown location is not substituted with a nearby row"),Read.Snapshot->Location(TEXT("9007199254740992")).IsValid());
    FString FixtureDirectory;
    if (FParse::Value(FCommandLine::Get(),TEXT("WarehouseInventoryFixtureDirectory="),FixtureDirectory))
    {
        for (const FString Id : {FString(TEXT("108")),FString(TEXT("66"))})
        {
            const double Start=FPlatformTime::Seconds();
            const auto Fixture=WarehouseLocationSnapshot::LoadCached(FixtureDirectory/Id,Id);
            if (!TestTrue(TEXT("Warehouse fixture readable"),Fixture.Snapshot.IsValid())) return false;
            const double Loaded=FPlatformTime::Seconds();
            const auto Page=Fixture.Snapshot->Page(TEXT("0"),100);
            if (!Page) {AddError(TEXT("Cannot read first cached page")); return false;}
            const FString Cursor=Page->GetStringField(TEXT("next_after_location_id"));
            const auto Second=Fixture.Snapshot->Page(Cursor,100);
            const auto Back=Fixture.Snapshot->Page(TEXT("0"),100);
            if (!TestTrue(TEXT("Next and previous pages readable"),Second && Back)) return false;
            const FString DetailId=Id==TEXT("108") ? TEXT("4078851") : Page->GetArrayField(TEXT("locations"))[0]->AsObject()->GetStringField(TEXT("location_id"));
            const auto Detail=Fixture.Snapshot->Location(DetailId);
            if (!TestTrue(TEXT("Real cached location supplies a bounded detail preview"),Detail.IsValid())) return false;
            const auto DetailRow=Detail->GetObjectField(TEXT("location"));
            TestEqual(TEXT("Cached preview keeps warehouse"),Detail->GetStringField(TEXT("warehouse_id")),Id);
            TestEqual(TEXT("Cached preview keeps selected ID"),DetailRow->GetStringField(TEXT("location_id")),DetailId);
            TestTrue(TEXT("Cached preview retains source inventory"),DetailRow->HasTypedField<EJson::Object>(TEXT("inventory")));
            TestFalse(TEXT("Real cached preview has no fabricated SKU items"),DetailRow->HasField(TEXT("items")));
            TestTrue(TEXT("Cursor advanced"),Cursor!=Second->GetStringField(TEXT("next_after_location_id")));
            TestEqual(TEXT("Identical cursor returns same page"),Back->GetStringField(TEXT("next_after_location_id")),Cursor);
            for (const auto& Value : Second->GetArrayField(TEXT("locations")))
            {
                const auto Location=Value->AsObject();
                const auto* Match=Fixture.Snapshot->FindById(Location->GetStringField(TEXT("location_id")));
                if (!TestTrue(TEXT("Exact indexed ID and code agree with full cached row"),
                    Match && Match->Code==Location->GetStringField(TEXT("location_code")))) return false;
            }
            AddInfo(FString::Printf(TEXT("warehouse=%s rows=%d cache_load_ms=%.1f three_pages_ms=%.1f cursor=%s"),
                *Id,Fixture.Snapshot->Locations.Num(),(Loaded-Start)*1000,(FPlatformTime::Seconds()-Loaded)*1000,*Cursor));
            int32 StateCounts[3]={0,0,0};
            for (const auto& Location:Fixture.Snapshot->Locations)
                ++StateCounts[static_cast<uint8>(Location.State)];
            const double FilterStart=FPlatformTime::Seconds();
            TSharedPtr<FJsonObject> OccupiedFirst;
            for (const auto State:{EGHSInventoryState::Unknown,EGHSInventoryState::Empty,EGHSInventoryState::Occupied})
            {
                const auto Filtered=Fixture.Snapshot->Page(TEXT("0"),100,State);
                if (!TestTrue(TEXT("Real cached filtered page readable"),Filtered.IsValid())) return false;
                TestEqual(TEXT("Filter fills first page from the full cached warehouse"),
                    Filtered->GetArrayField(TEXT("locations")).Num(),FMath::Min(100,StateCounts[static_cast<uint8>(State)]));
                for (const auto& Value:Filtered->GetArrayField(TEXT("locations")))
                {
                    const auto* Match=Fixture.Snapshot->FindById(Value->AsObject()->GetStringField(TEXT("location_id")));
                    if (!TestTrue(TEXT("Every cached filtered row matches the requested state"),Match && Match->State==State)) return false;
                }
                if (State==EGHSInventoryState::Occupied) OccupiedFirst=Filtered;
            }
            if (StateCounts[static_cast<uint8>(EGHSInventoryState::Occupied)]>100)
            {
                const FString OccupiedCursor=OccupiedFirst->GetStringField(TEXT("next_after_location_id"));
                const auto OccupiedSecond=Fixture.Snapshot->Page(OccupiedCursor,100,EGHSInventoryState::Occupied);
                if (!TestTrue(TEXT("Second occupied cached page readable"),OccupiedSecond.IsValid())) return false;
                TestEqual(TEXT("Second occupied page fills remaining matches"),
                    OccupiedSecond->GetArrayField(TEXT("locations")).Num(),
                    FMath::Min(100,StateCounts[static_cast<uint8>(EGHSInventoryState::Occupied)]-100));
                FString Previous=OccupiedCursor;
                for (const auto& Value:OccupiedSecond->GetArrayField(TEXT("locations")))
                {
                    const FString LocationId=Value->AsObject()->GetStringField(TEXT("location_id"));
                    const auto* Match=Fixture.Snapshot->FindById(LocationId);
                    if (!TestTrue(TEXT("Occupied cached continuation advances in exact numeric ID order"),
                        Match && Match->State==EGHSInventoryState::Occupied &&
                        (LocationId.Len()>Previous.Len() || (LocationId.Len()==Previous.Len() && LocationId>Previous)))) return false;
                    Previous=LocationId;
                }
            }
            AddInfo(FString::Printf(TEXT("warehouse=%s occupied=%d empty=%d unknown=%d filtered_pages_ms=%.2f"),
                *Id,StateCounts[static_cast<uint8>(EGHSInventoryState::Occupied)],StateCounts[static_cast<uint8>(EGHSInventoryState::Empty)],
                StateCounts[static_cast<uint8>(EGHSInventoryState::Unknown)],(FPlatformTime::Seconds()-FilterStart)*1000));
        }
    }
    return true;
}
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWarehouseInventoryFilteredPagesTest, "GHS.Inventory.Live.FilteredSnapshotPages",
    GHSAutomationTests::ApplicationContextMask | EAutomationTestFlags::ProductFilter)

bool FWarehouseInventoryFilteredPagesTest::RunTest(const FString&)
{
    const FString Directory=FPaths::ProjectSavedDir()/TEXT("Automation/InventoryFilters")/FGuid::NewGuid().ToString();
    IFileManager::Get().MakeDirectory(*Directory,true);
    ON_SCOPE_EXIT { IFileManager::Get().DeleteDirectory(*Directory,false,true); };
    // The first full unfiltered batch is empty. Occupied rows are sparse and
    // deliberately unsorted; one ID cannot be represented exactly by JS numbers.
    const auto Row=[](const FString& Id,const TCHAR* Quantity,int32 Count)
    {
        return FString::Printf(TEXT("{\"location_id\":\"%s\",\"location_code\":\"BIN-%s\",\"location_layer\":4,")
            TEXT("\"inventory\":{\"quantity\":%s,\"inventory_record_count\":%d,\"sku_count\":0,\"available_quantity\":0,")
            TEXT("\"freeze_quantity\":0,\"allocation_quantity\":0,\"wait_move_in_quantity\":0,\"wait_move_out_quantity\":0,")
            TEXT("\"inventory_updated_at_utc8\":null}}"),*Id,*Id,Quantity,Count);
    };
    TArray<FString> Rows;
    Rows.Add(Row(TEXT("9007199254740993"),TEXT("5"),1));
    for (int32 I=1; I<=100; ++I) Rows.Add(Row(FString::FromInt(I),TEXT("0"),0));
    Rows.Add(Row(TEXT("101"),TEXT("3"),1));
    Rows.Add(Row(TEXT("102"),TEXT("0"),0));
    Rows.Add(Row(TEXT("103"),TEXT("null"),1));
    Rows.Add(Row(TEXT("104"),TEXT("7"),1));
    // An empty row beyond the last occupied row must not create a phantom next page.
    Rows.Add(Row(TEXT("9007199254740994"),TEXT("0"),0));
    const auto Ids=[](const TSharedPtr<FJsonObject>& Page)
    {
        TArray<FString> Result;
        if (Page) for (const auto& Value:Page->GetArrayField(TEXT("locations")))
            Result.Add(Value->AsObject()->GetStringField(TEXT("location_id")));
        return FString::Join(Result,TEXT(","));
    };
    for (const FString WarehouseId : {FString(TEXT("108")),FString(TEXT("66"))})
    {
        const FString WarehouseDirectory=Directory/WarehouseId;
        IFileManager::Get().MakeDirectory(*WarehouseDirectory,true);
        const FString Body=FString::Printf(TEXT("{\"warehouse_id\":\"%s\",\"source_read_at_utc\":\"2026-12-07T00:00:00Z\",")
            TEXT("\"source_mode\":\"odps\",\"source_partition\":\"20261206\",\"freshness_status\":\"unverified\",")
            TEXT("\"complete_through_utc\":null,\"locations\":[%s],\"next_after_location_id\":null}"),
            *WarehouseId,*FString::Join(Rows,TEXT(",")));
        if (!TestTrue(TEXT("Save full warehouse fixture"),FFileHelper::SaveStringToFile(Body,*(WarehouseDirectory/TEXT("1.snapshot")),
            FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))) return false;
        const auto Read=WarehouseLocationSnapshot::LoadCached(WarehouseDirectory,WarehouseId);
        if (!TestTrue(TEXT("Load full warehouse fixture"),Read.Snapshot.IsValid())) return false;
        const auto& Snapshot=Read.Snapshot;
        auto All=Snapshot->Page(TEXT("0"),100);
        auto First=Snapshot->Page(TEXT("0"),2,EGHSInventoryState::Occupied);
        auto Last=Snapshot->Page(TEXT("104"),2,EGHSInventoryState::Occupied);
        auto Exhausted=Snapshot->Page(TEXT("9007199254740993"),2,EGHSInventoryState::Occupied);
        auto Unknown=Snapshot->Page(TEXT("0"),100,EGHSInventoryState::Unknown);
        auto Empty=Snapshot->Page(TEXT("100"),100,EGHSInventoryState::Empty);
        if (!TestTrue(TEXT("All filtered pages readable"),All && First && Last && Exhausted && Unknown && Empty)) return false;
        TestEqual(TEXT("Unfiltered batch still includes first 100 locations"),All->GetArrayField(TEXT("locations")).Num(),100);
        TestEqual(TEXT("All cursor is independent of the selected state"),All->GetStringField(TEXT("next_after_location_id")),FString(TEXT("100")));
        TestEqual(TEXT("Occupied filter finds rows beyond the first unfiltered batch"),Ids(First),FString(TEXT("101,104")));
        TestEqual(TEXT("Filtered continuation ends at the last matching row returned"),First->GetStringField(TEXT("next_after_location_id")),FString(TEXT("104")));
        TestEqual(TEXT("Sparse next page retains exact 64-bit ID"),Ids(Last),FString(TEXT("9007199254740993")));
        TestTrue(TEXT("Nonmatching tail does not create another occupied page"),Last->HasTypedField<EJson::Null>(TEXT("next_after_location_id")));
        TestEqual(TEXT("Exhausted filter is empty"),Ids(Exhausted),FString());
        TestTrue(TEXT("Exhausted filter has no continuation"),Exhausted->HasTypedField<EJson::Null>(TEXT("next_after_location_id")));
        TestEqual(TEXT("Unknown is independently filtered across the warehouse"),Ids(Unknown),FString(TEXT("103")));
        TestTrue(TEXT("One unknown row ends its result set"),Unknown->HasTypedField<EJson::Null>(TEXT("next_after_location_id")));
        TestEqual(TEXT("Empty filter skips occupied and unknown rows"),Ids(Empty),FString(TEXT("102,9007199254740994")));
        TestEqual(TEXT("Filtered page keeps warehouse identity"),First->GetStringField(TEXT("warehouse_id")),WarehouseId);
        TestEqual(TEXT("Filtered page keeps source partition"),First->GetStringField(TEXT("source_partition")),FString(TEXT("20261206")));
        TestEqual(TEXT("Raw detail fields survive filtering"),First->GetArrayField(TEXT("locations"))[0]->AsObject()->GetNumberField(TEXT("location_layer")),4.0);
        TestEqual(TEXT("Returning to first filtered page is stable"),Ids(Snapshot->Page(TEXT("0"),2,EGHSInventoryState::Occupied)),Ids(First));
        const FString NoOccupiedDirectory=WarehouseDirectory/TEXT("NoOccupied");
        IFileManager::Get().MakeDirectory(*NoOccupiedDirectory,true);
        const FString EmptyBody=Body.Replace(*FString::Join(Rows,TEXT(",")),*Row(TEXT("1"),TEXT("0"),0));
        if (!TestTrue(TEXT("Save warehouse with no occupied locations"),FFileHelper::SaveStringToFile(EmptyBody,
            *(NoOccupiedDirectory/TEXT("1.snapshot")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))) return false;
        const auto EmptyRead=WarehouseLocationSnapshot::LoadCached(NoOccupiedDirectory,WarehouseId);
        if (!TestTrue(TEXT("Load warehouse with no occupied locations"),EmptyRead.Snapshot.IsValid())) return false;
        const auto NoMatches=EmptyRead.Snapshot->Page(TEXT("0"),100,EGHSInventoryState::Occupied);
        if (!TestTrue(TEXT("No matches returns a valid page"),NoMatches.IsValid())) return false;
        TestEqual(TEXT("Whole-warehouse no matches is genuinely empty"),NoMatches->GetArrayField(TEXT("locations")).Num(),0);
        TestTrue(TEXT("No matches has no phantom continuation"),NoMatches->HasTypedField<EJson::Null>(TEXT("next_after_location_id")));
    }
    return true;
}
#endif
