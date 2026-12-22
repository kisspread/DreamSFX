#include "DreamSFXField.h"

namespace
{
    struct FDreamZoneKey
    {
        FIntVector Cell;
        FName Kind, Medium;
        int32 LOD;
        bool operator==(const FDreamZoneKey& B) const { return Cell==B.Cell && Kind==B.Kind && Medium==B.Medium && LOD==B.LOD; }
        friend uint32 GetTypeHash(const FDreamZoneKey& K)
        {
            return HashCombineFast(HashCombineFast(GetTypeHash(K.Cell),GetTypeHash(K.Kind)),
                HashCombineFast(GetTypeHash(K.Medium),uint32(K.LOD)));
        }
    };
}

void UDreamSFXField::Group(const TArray<FDreamSFXParticleEvent>& Events, FVector Listener,
    TArray<FDreamSFXZone>& Zones, float RadiusCm, int32 Budget, float CellCm)
{
    Zones.Reset();
    if (Budget<=0 || RadiusCm<=0 || !FMath::IsFinite(RadiusCm) || !FMath::IsFinite(CellCm) || Listener.ContainsNaN()) return;
    Budget=FMath::Min(Budget,32);
    CellCm=FMath::Max(CellCm,1.f);
    // Keys include the sound class at close range. A valve and its landing
    // must remain distinct even if they occupy the same spatial cell.
    TMap<FDreamZoneKey,FDreamSFXZone> Bins;
    for (const auto& E : Events)
    {
        if (E.Position.ContainsNaN() || E.Normal.ContainsNaN() || !FMath::IsFinite(E.EnergyJ) ||
            !FMath::IsFinite(E.WindowSeconds) || !FMath::IsFinite(E.SpeedCmS) ||
            !FMath::IsFinite(E.EventsPerSecond) || !FMath::IsFinite(E.Fill) || E.EnergyJ<=0 || E.WindowSeconds<=0) continue;
        const double D2=FVector::DistSquared(E.Position,Listener);
        if (D2>=double(RadiusCm)*RadiusCm) continue;
        const float D=float(FMath::Sqrt(D2)/RadiusCm);
        const int32 LOD=D<.4f ? 0 : D<.7f ? 1 : 2;
        const FVector Grid=E.Position/(LOD==0 ? CellCm : CellCm*6);
        FDreamZoneKey K{LOD==2 ? FIntVector::ZeroValue : FIntVector(FMath::FloorToInt(Grid.X),FMath::FloorToInt(Grid.Y),FMath::FloorToInt(Grid.Z)),
            LOD==0 ? E.Kind : FName(TEXT("Bed")), LOD==0 ? E.Medium : NAME_None, LOD};
        auto& Z=Bins.FindOrAdd(K);
        Z.Cell=K.Cell;
        Z.LOD=LOD;
        auto& S=Z.Signal;
        S.Kind=K.Kind; S.Medium=K.Medium;
        const float Power=FMath::Min(1.e9f,E.EnergyJ/E.WindowSeconds);
        if(Power<=0) continue;
        Z.Power+=Power;
        const float Weight=Power/Z.Power;
        S.Position=FMath::Lerp(S.Position,E.Position,Weight);
        S.Normal=FMath::Lerp(S.Normal,E.Normal,Weight);
        S.SpeedCmS=FMath::Lerp(S.SpeedCmS,E.SpeedCmS,Weight);
        S.Fill=FMath::Lerp(S.Fill,E.Fill,Weight);
        S.EventsPerSecond+=E.EventsPerSecond;
        S.WindowSeconds=FMath::Lerp(S.WindowSeconds,E.WindowSeconds,Weight);
        S.EnergyJ=Z.Power*S.WindowSeconds;
        const float Gain=1.f-FMath::SmoothStep(.10f,1.f,D);
        Z.AudiblePower+=Power*Gain*Gain;
        ++Z.Count;
    }
    // Keep only the most audible zones. Work is linear in the number of bins
    // for a fixed voice budget, including one far-field bed at most.
    for(auto& Pair : Bins)
    {
        auto& Z=Pair.Value;
        if(Z.AudiblePower<=0) continue;
        int32 At=0;
        while(At<Zones.Num() && Zones[At].AudiblePower>=Z.AudiblePower) ++At;
        if(At>=Budget) continue;
        if(Zones.Num()==Budget) Zones.Pop(EAllowShrinking::No);
        Z.Signal.Normal.Normalize();
        Zones.Insert(Z,At);
    }
}
