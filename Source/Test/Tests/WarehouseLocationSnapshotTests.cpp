#include "../WarehouseLocationSnapshot.h"
#if WITH_DEV_AUTOMATION_TESTS
#include "GHSAutomationTestFlags.h"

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
#endif
