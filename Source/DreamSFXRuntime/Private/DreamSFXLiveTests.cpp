#include "DreamSFXLive.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Components/AudioComponent.h"
#include "DreamSFXGraphAsset.h"
#include "DreamSFXGraphCompiler.h"
#include "DreamSFXGraphInstance.h"
#include "MetasoundSource.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDreamSFXLiveTest, "DreamSFX.Runtime.LiveControls",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FDreamSFXLiveTest::RunTest(const FString&)
{
    using namespace DreamSFX::V2;
    FString Error;
    auto* Audio = NewObject<UAudioComponent>();
    TestFalse(TEXT("Missing source"), UDreamSFXLive::Drive(Audio, {}, Error));
    auto Result = FGraphCompiler::Compile(TEXT(
        "sound test.live\npreview .1 s\nclock 100 Hz\ninput power range 0 1 default 0\n"
        "bus test { sine(hz=300) -> amp=gain(level=0) }\n"
        "state idle { tick update }\nrule update { test.amp:level=target(power,.005) at now }\n"
        "output test.amp\n"));
    if (!TestTrue(TEXT("Compile live sound"), Result.Graph.IsValid())) return false;
    auto* Source = NewObject<UMetaSoundSource>();
    NewObject<UDreamSFXGraphAsset>(Source, TEXT("DreamSFXGraph"))->Initialize(Result.Graph, false);
    Audio->SetSound(Source);
    TestTrue(TEXT("Prime before play"), UDreamSFXLive::Drive(Audio, {{TEXT("power"), 2.f}}, Error, TEXT("idle")));
    TestFalse(TEXT("Reject unknown state"), UDreamSFXLive::Drive(Audio, {}, Error, TEXT("unknown")));
    TestFalse(TEXT("Reject duplicate"), UDreamSFXLive::Drive(Audio,
        {{TEXT("power"), .5f}, {TEXT("power"), .3f}}, Error));
    TestFalse(TEXT("Reject non-finite"), UDreamSFXLive::Drive(Audio,
        {{TEXT("power"), std::numeric_limits<float>::infinity()}}, Error));
    TestFalse(TEXT("Reject entire batch"), UDreamSFXLive::Drive(Audio,
        {{TEXT("power"), 0.f}, {TEXT("unknown"), .3f}}, Error));
    const auto& Params = Audio->GetInstanceParameters();
    const auto* Value = Params.FindByPredicate([](const auto& P){return P.ParamName == TEXT("power");});
    const auto* State = Params.FindByPredicate([](const auto& P){return P.ParamName == TEXT("State");});
    if (!TestTrue(TEXT("Clamped and unchanged after rejection"), Value && Value->FloatParam == 1.f &&
        State && State->StringParam == TEXT("idle"))) return false;
    FGraphInstance Player;
    if (!Player.Prepare(Result.Graph, 48000, Error)) { AddError(Error); return false; }
    Player.SetState(FName(*State->StringParam));
    Player.SetInput(Value->ParamName, Value->FloatParam);
    float Stereo[512];
    auto Peak = [&]()
    {
        for (int I=0; I<32; ++I) Player.Render(Stereo, 256);
        float Out = 0.f;
        for (float V : Stereo) Out = FMath::Max(Out, FMath::Abs(V));
        return Out;
    };
    TestTrue(TEXT("Sustains beyond preview"), Peak() > .8f && !Player.IsFinished());
    Player.SetInput(TEXT("power"), 0.);
    TestTrue(TEXT("Releases to silence"), Peak() < .0001f && !Player.HasRenderError());
    return true;
}
#endif
