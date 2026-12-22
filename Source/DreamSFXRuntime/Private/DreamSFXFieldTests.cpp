#include "DreamSFXField.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDreamSFXFieldTest, "DreamSFX.Runtime.ParticleField",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FDreamSFXFieldTest::RunTest(const FString&)
{
    TArray<FDreamSFXParticleEvent> Events;
    TArray<FDreamSFXZone> Zones;
    auto Add=[&](double X,float Joules,FName Name=TEXT("Impact"))
    {
        auto& E=Events.AddDefaulted_GetRef();
        E.Position=FVector(X,0,0); E.Kind=Name;
        E.EnergyJ=Joules; E.WindowSeconds=.1f;
    };
    Add(10,1); Add(30,3); Add(15,1,TEXT("Jet")); Add(-250,2);
    Add(3210,1000); Add(0,-10); Add(0,std::numeric_limits<float>::infinity());
    UDreamSFXField::Group(Events,FVector::ZeroVector,Zones);
    if(!TestEqual(TEXT("Separate sides and material classes"),Zones.Num(),3)) return false;
    TestEqual(TEXT("Power in watts"),Zones[0].Power,40.f);
    TestTrue(TEXT("Energy-weighted position"),FMath::IsNearlyEqual(Zones[0].Signal.Position.X,25.));
    Add(1600,4); Add(2600,6); Add(-2700,7);
    UDreamSFXField::Group(Events,FVector::ZeroVector,Zones);
    TestEqual(TEXT("Bounded mid and far"),Zones.Num(),5);
    TestTrue(TEXT("One far bed"),Zones.ContainsByPredicate([](const auto& Z){return Z.LOD==2 && Z.Count==2;}));
    for(int32 I=0;I<10000;++I) Add(50000.+I,5);
    UDreamSFXField::Group(Events,FVector::ZeroVector,Zones,3200,2);
    TestEqual(TEXT("Budget"),Zones.Num(),2);
    UDreamSFXField::Group(Events,FVector(500000,0,0),Zones);
    TestTrue(TEXT("Outside radius"),Zones.IsEmpty());
    UDreamSFXField::Group(Events,FVector::ZeroVector,Zones,3200,0);
    TestTrue(TEXT("Disabled"),Zones.IsEmpty());
    return true;
}
#endif
