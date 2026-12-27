#if WITH_DEV_AUTOMATION_TESTS

#include "DreamSFXRetroEngine.h"
#include "DreamSFXSineEngine.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDreamSFXVoiceSpans, "DreamSFX.Agent.Render.VoiceSpans",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FDreamSFXVoiceSpans::RunTest(const FString&)
{
    auto Compare = [&](IDreamSFXInstrumentEngine& Batch, IDreamSFXInstrumentEngine& Scalar, int32 Rate)
    {
        Batch.Prepare(Rate);
        Scalar.Prepare(Rate);
        auto Both = [&](auto&& Op) { Op(Batch); Op(Scalar); };
        for (int32 Pass = 0; Pass < 2; ++Pass)
        {
            Both([](auto& V) { V.ResetVoices(); V.NoteOnSeeded(1, 67, .67f, 11, 1921); });
            for (int32 Event = 0; Event < 4; ++Event)
            {
                if (Event == 1) Both([](auto& V) { V.SetSustainPedal(true); V.NoteOff(1, true); V.SetPitchRatio(1.05f); });
                if (Event == 2) Both([](auto& V) { V.NoteOnSeeded(2, 57, .55f, 19, 893); });
                if (Event == 3) Both([](auto& V) { V.SetSustainPedal(false); V.NoteOff(2, false); });
                const int32 Limit = Event == 3 ? Rate / 5 : (Event == 2 ? 48 : 539);
                for (int32 At = 0; At < Limit; )
                {
                    const int32 MaxFrames = FMath::Min(539, Limit - At);
                    const int32 Span = Batch.GetTailSpan(MaxFrames);
                    if (!Span && !Scalar.HasActiveVoices()) break;
                    if (Span <= 0 || Span > MaxFrames) return false;
                    float A[1078] = {}, B[1078] = {};
                    Batch.Render(A, Span);
                    for (int32 I = 0; I < Span; ++I)
                    {
                        if (!Scalar.HasActiveVoices()) return false;
                        Scalar.Render(B + 2 * I, 1);
                    }
                    if (FMemory::Memcmp(A, B, 2 * sizeof(float) * Span) ||
                        Batch.HasActiveVoices() != Scalar.HasActiveVoices()) return false;
                    At += Span;
                }
            }
            if (Scalar.HasActiveVoices() || Batch.HasActiveVoices() || Batch.GetTailSpan(8) != 0) return false;
        }
        return true;
    };
    for (int32 Rate : {8000, 44100, 48000, 96000})
    {
        auto A = MakeUnique<FDreamSFXSineEngine>(-12.f, 1);
        auto B = MakeUnique<FDreamSFXSineEngine>(-12.f, 1);
        TestTrue(TEXT("Sine release spans preserve samples and endpoint"), Compare(*A, *B, Rate));
        for (bool bNoise : {false, true})
        {
            auto Left = MakeUnique<FDreamSFXRetroEngine>(-12.f, 1, bNoise);
            auto Right = MakeUnique<FDreamSFXRetroEngine>(-12.f, 1, bNoise);
            TestTrue(TEXT("Block oscillator and single-frame reference agree"), Compare(*Left, *Right, Rate));
        }
    }
    return !HasAnyErrors();
}
#endif
