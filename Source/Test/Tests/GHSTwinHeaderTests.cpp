#if WITH_DEV_AUTOMATION_TESTS
#include "../GHSTwinHeaderLayout.h"
#include "../GHSTwinLayout.h"
#include "../GHSTwinTypography.h"
#include "GHSAutomationTestFlags.h"
#include "Misc/Paths.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSTwinHeaderReflow,
    "GHS.TwinUI.Layout.AddressClockReflowsAndKeepsInputBounds",GHSAutomationTests::ApplicationContextMask|EAutomationTestFlags::ProductFilter)
bool FGHSTwinHeaderReflow::RunTest(const FString&)
{
    auto Intersects=[](FVector2D A,FVector2D AS,FVector2D B,FVector2D BS)
    { return A.X<B.X+BS.X && A.X+AS.X>B.X && A.Y<B.Y+BS.Y && A.Y+AS.Y>B.Y; };
    for(double Width:{320.,390.,440.,533.,534.,563.,564.,600.,619.,620.,639.,640.,759.,760.,800.,999.,1000.,1024.,1249.,1250.,1366.,1539.,1540.,1634.,1635.,1699.,1700.,1920.,2560.})
    {
        const auto H=FGHSTwinHeaderLayout::Calculate(Width);
        const auto Scene=FGHSTwinLayout::Calculate(FVector2D(Width,900));
        TestFalse(TEXT("Address and clock never overlap"),Intersects(H.AddressPosition,H.AddressSize,H.ClockPosition,H.ClockSize));
        for(const auto& Item:{TPair<FVector2D,FVector2D>(H.AddressPosition,H.AddressSize),TPair<FVector2D,FVector2D>(H.ClockPosition,H.ClockSize),TPair<FVector2D,FVector2D>(H.ReturnButtonPosition,H.ReturnButtonSize)})
        {
            TestTrue(TEXT("Address, clock and return slot stay inside viewport"),Item.Key.X>=0 && Item.Key.X+Item.Value.X<=Width && Item.Key.Y>=0 && Item.Key.Y+Item.Value.Y<=H.Height);
            TestFalse(TEXT("Information does not overlap the panel toggle"),Intersects(Item.Key,Item.Value,H.PanelButtonPosition,H.PanelButtonSize));
            TestFalse(TEXT("Information does not toggle the panel"),H.IsPanelButton(Item.Key+Item.Value*.5));
            TestFalse(TEXT("Information cannot select objects behind the header"),Scene.IsScenePoint(Item.Key+Item.Value*.5));
        }
        for(const auto& Pair:{TPair<FVector2D,FVector2D>(H.AddressPosition,H.AddressSize),TPair<FVector2D,FVector2D>(H.ClockPosition,H.ClockSize),TPair<FVector2D,FVector2D>(H.BrandPosition,H.BrandSize),TPair<FVector2D,FVector2D>(H.PanelButtonPosition,H.PanelButtonSize)})
            TestFalse(TEXT("Region selector stays clear of other controls"),Intersects(H.RegionPosition,H.RegionSize,Pair.Key,Pair.Value));
        TestFalse(TEXT("Return never covers the address"),Intersects(H.ReturnButtonPosition,H.ReturnButtonSize,H.AddressPosition,H.AddressSize));
        TestFalse(TEXT("Return never covers the clock"),Intersects(H.ReturnButtonPosition,H.ReturnButtonSize,H.ClockPosition,H.ClockSize));
        TestFalse(TEXT("Return never covers the brand"),Intersects(H.ReturnButtonPosition,H.ReturnButtonSize,H.BrandPosition,H.BrandSize));
        TestTrue(TEXT("Return uses the compact header footprint"),H.ReturnButtonSize.Equals(FVector2D(152,40)));
        TestTrue(TEXT("Panel toggle center remains clickable"),H.IsPanelButton(H.PanelButtonPosition+H.PanelButtonSize*.5));
        TestFalse(TEXT("Below toggle is not another toggle target"),H.IsPanelButton(H.PanelButtonPosition+H.PanelButtonSize+FVector2D(-8,1)));
        TestEqual(TEXT("Scene begins below the complete header"),Scene.ScenePosition.Y,H.Height);
        if(H.bSingleRow)
            TestEqual(TEXT("Clock ends one gutter before the panel toggle"),H.PanelButtonPosition.X-H.ClockPosition.X-H.ClockSize.X,20.);
    }
    TestEqual(TEXT("At 533 the clock wraps below the address"),FGHSTwinHeaderLayout::Calculate(533).Height,208.);
    TestEqual(TEXT("At 534 the compact clock fits beside the address"),FGHSTwinHeaderLayout::Calculate(534).Height,163.);
    TestEqual(TEXT("1000 pixel header moves information below the return control"),FGHSTwinHeaderLayout::Calculate(1000).Height,116.);
    TestEqual(TEXT("1249 pixel header retains safe two-row layout"),FGHSTwinHeaderLayout::Calculate(1249).Height,116.);
    TestEqual(TEXT("1540 pixel header fits a single row"),FGHSTwinHeaderLayout::Calculate(1540).Height,68.);
    return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FGHSTwinHeaderGlyphs,
    "GHS.TwinUI.Layout.AddressClockTextFitsActualFont",GHSAutomationTests::ApplicationContextMask|EAutomationTestFlags::ProductFilter)
bool FGHSTwinHeaderGlyphs::RunTest(const FString&)
{
    const FString Path=FPaths::ProjectContentDir()/TEXT("GHSNormalWarehouse/HUD/Fonts/DroidSansFallback.ttf");
    const auto City=GHSTwinTypography::Measure(TEXT("San Bernardino, CA 92407 美国"),FSlateFontInfo(Path,11));
    const auto Street=GHSTwinTypography::Measure(TEXT("17335 Glen Helen Pkwy"),FSlateFontInfo(Path,13));
    const auto Header=FGHSTwinHeaderLayout::Calculate(320);
    const FSlateFontInfo ClockFont(Path,Header.ClockFontSize);
    const auto Label=GHSTwinTypography::Measure(TEXT("仓库当地时间"),ClockFont);
    const auto Line=GHSTwinTypography::Measure(TEXT("仓库当地时间 08:08:08"),ClockFont);
    TestTrue(TEXT("Measured font exists"),City.Size.X>0 && Label.Size.X>0);
    TestTrue(TEXT("Full city and street fit reserved address width"),City.Size.X<=242 && Street.Size.X<=242);
    const double BaselineOrigin=Line.CenteredOriginY(Header.ClockSize.Y);
    for(const TCHAR* Value:{TEXT("00:00:00"),TEXT("11:11:11"),TEXT("23:59:59")})
    {
        const auto Time=GHSTwinTypography::Measure(Value,ClockFont);
        TestTrue(TEXT("Label and all eight time characters fit on one row"),Header.ClockLabelInset+Label.Size.X+Header.ClockTextGap+Time.Size.X<=Header.ClockSize.X);
        TestTrue(TEXT("Time stays inside the shared text row"),BaselineOrigin+Time.InkTop>=0 && BaselineOrigin+Time.InkBottom<=Header.ClockSize.Y);
    }
    TestTrue(TEXT("Label stays inside the shared text row"),BaselineOrigin+Label.InkTop>=0 && BaselineOrigin+Label.InkBottom<=Header.ClockSize.Y);
    const auto Brand=GHSTwinTypography::Measure(TEXT("GHS 数字孪生"),FSlateFontInfo(Path,17));
    TestTrue(TEXT("Compact brand leaves room for the narrow panel toggle"),57+Brand.Size.X<208);
    return true;
}
#endif
