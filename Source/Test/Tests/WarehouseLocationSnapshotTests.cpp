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
        }
    }
    return true;
}
#endif
