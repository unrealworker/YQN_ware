#pragma once
#include "CoreMinimal.h"

/** Drawing, world picking and the return browser all use these logical coordinates. */
struct FGHSTwinHeaderLayout
{
    static constexpr int32 ClockFontSize=12;
    static constexpr double ClockLabelInset=26, ClockTextGap=8;
    double Height=68, BrandRowHeight=68;
    FVector2D AddressPosition, ClockPosition, PanelButtonPosition, RegionPosition;
    FVector2D BrandPosition=FVector2D(211,15), BrandSize=FVector2D(166,38);
    FVector2D ReturnButtonPosition=FVector2D(20,14), ReturnButtonSize=FVector2D(152,40);
    FVector2D AddressSize=FVector2D(410,38), ClockSize=FVector2D(212,38);
    FVector2D PanelButtonSize=FVector2D(148,38), RegionSize=FVector2D(178,38);
    bool bSingleRow=false,bCompactBrand=false;
    static FGHSTwinHeaderLayout Calculate(double Width)
    {
        FGHSTwinHeaderLayout L;
        L.bSingleRow=Width>=1540;
        L.PanelButtonPosition=FVector2D(Width-182,15);
        if(L.bSingleRow)
        {
            L.AddressPosition=FVector2D(404,15);
            L.ClockPosition=FVector2D(L.PanelButtonPosition.X-20-L.ClockSize.X,15);
            L.RegionPosition=FVector2D(FMath::Clamp(Width*.477,824.,Width-746),15);
            if(Width<1700) {L.AddressSize.X=374;L.RegionPosition.X=786;}
            return L;
        }
        L.Height=116; L.BrandRowHeight=64;
        L.AddressSize=FVector2D(270,44);
        L.AddressPosition=FVector2D(20,64);L.ClockPosition=FVector2D(Width-20-L.ClockSize.X,67);
        L.RegionPosition=FVector2D(Width-378,15);
        if(Width<760)
        {
            L.RegionSize.X=142;L.RegionPosition=FVector2D(20,115);L.Height=163;
        }
        if(Width<620)
        {
            L.BrandPosition=FVector2D(20,64);L.BrandSize.X=150;
            L.RegionPosition=FVector2D(Width-162,64);
            L.AddressPosition=FVector2D(20,111);
            if(L.AddressPosition.X+L.AddressSize.X+12<=L.ClockPosition.X)
                L.ClockPosition.Y=114;
            else
            {
                L.ClockPosition=FVector2D(20,156);
                L.Height=208;
            }
        }
        if(Width<400)
        {
            L.PanelButtonSize.X=112;L.PanelButtonPosition.X=Width-130;L.BrandSize.X=132;L.bCompactBrand=true;
        }
        return L;
    }
    bool IsPanelButton(FVector2D P) const
    {
        return P.X>=PanelButtonPosition.X && P.X<PanelButtonPosition.X+PanelButtonSize.X
            && P.Y>=PanelButtonPosition.Y && P.Y<PanelButtonPosition.Y+PanelButtonSize.Y;
    }
    bool IsRegionButton(FVector2D P) const
    {
        return P.X>=RegionPosition.X && P.X<RegionPosition.X+RegionSize.X
            && P.Y>=RegionPosition.Y && P.Y<RegionPosition.Y+RegionSize.Y;
    }
    FVector2D RegionMenuPosition() const {return FVector2D(RegionPosition.X,Height+6);}
};
