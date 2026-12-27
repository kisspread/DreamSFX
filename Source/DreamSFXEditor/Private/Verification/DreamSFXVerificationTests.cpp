#include "Verification/DreamSFXVerification.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Agent/DreamSFXAgent.h"
#include "Async/Async.h"
#include "DreamSFXVerificationPrivate.h"
#include "Dom/JsonObject.h"
#include "DreamSFXGraphCompiler.h"
#include "DreamSFXGraphInstance.h"
#include "DreamSFXGraphPreview.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#include <cmath>
#include <limits>

namespace DreamSFX::Agent::VerificationTests
{
    static V2::FGraphPtr Compile(FAutomationTestBase& Test)
    {
        const auto Result = V2::FGraphCompiler::Compile(TEXT(R"(sound test.controlled
preview .3 s
clock 25 Hz
input level range 0 1 default 0
input side range -1 1 default 0
audition { level=.4 }
bus test {
    sine(hz=413) -> amp=gain(level=0) -> place=pan(position=0)
}
state idle { tick update }
state mute { enter quiet }
rule update {
    test.amp:level=target(level,.005) at now
    test.place:position=target(side,.005) at now
}
rule quiet { test.amp:level=target(0,.005) at now }
output test.place
)"));
        for (const auto& Issue : Result.Errors) Test.AddError(Issue.Pointer + TEXT(" ") + Issue.Message);
        return Result.Graph;
    }

    static TSharedRef<FJsonObject> Json(const FString& Text)
    {
        TSharedPtr<FJsonObject> Data;
        const bool bValid = FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Data);
        check(bValid && Data);
        return Data.ToSharedRef();
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVerifySignalMetrics, "DreamSFX.Agent.Verification.Metrics",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
    bool FVerifySignalMetrics::RunTest(const FString&)
    {
        TArray<float> Audio;
        for (int32 I = 0; I < 800; ++I)
        {
            const float A = I % 2 ? .25f : -.25f;
            Audio.Add(I < 400 ? A : 0.f);
            Audio.Add(I < 400 ? -A : 0.f);
        }
        FString Error;
        auto Report = MakeShared<FJsonObject>();
        auto Request = Json(TEXT(R"({
          "windowMs":25,
          "expect":[
            {"ms":[0,50],"minRmsDbfs":-12.1,"maxRmsDbfs":-12,"maxCorrelation":-0.99,"maxAbsDc":0},
            {"ms":[50,100],"silent":true}
          ]})"));
        if (!AnalyzeStereo(Audio, 8000, Request, Report, Error)) { AddError(Error); return false; }
        TestEqual(TEXT("Window count"), Report->GetArrayField(TEXT("windows")).Num(), 4);
        TestEqual(TEXT("Silent frames"), Report->GetNumberField(TEXT("silentFrames")), 400.);
        TestEqual(TEXT("Last audible frame is inclusive"), Report->GetNumberField(TEXT("lastActiveFrame")), 399.);
        TestEqual(TEXT("Peak"), Report->GetNumberField(TEXT("peak")), .25);
        TestEqual(TEXT("RMS across both channels and the quiet tail"), Report->GetNumberField(TEXT("rms")), FMath::Sqrt(.03125));

        // A zero signal must not pass a direction test. The earliest failed window
        // is temporal, even when assertions were written in another order.
        Report = MakeShared<FJsonObject>();
        Request = Json(TEXT(R"({"expect":[{"ms":[50,100],"leftOverRightDbMin":0},{"ms":[0,50],"silent":true}]})"));
        TestFalse(TEXT("Reject inverted expectations"), AnalyzeStereo(Audio, 8000, Request, Report, Error));
        TestEqual(TEXT("First chronological failure"), Report->GetNumberField(TEXT("firstFailedIndex")), 1.);
        TestFalse(TEXT("Silent directional test failed"), Report->GetArrayField(TEXT("assertions"))[0]->AsObject()->GetBoolField(TEXT("passed")));

        Audio[0] = -1.1f;
        Report = MakeShared<FJsonObject>();
        TestFalse(TEXT("Clipping cannot be excused by assertions"), AnalyzeStereo(Audio, 8000, Json(TEXT("{}")), Report, Error));
        TestEqual(TEXT("Clip code"), Report->GetStringField(TEXT("code")), FString(TEXT("DSFX233")));
        Audio[0] = std::numeric_limits<float>::quiet_NaN();
        Report = MakeShared<FJsonObject>();
        TestFalse(TEXT("NaN rejected"), AnalyzeStereo(Audio, 8000, Json(TEXT("{}")), Report, Error));
        TestEqual(TEXT("Invalid sample position"), Report->GetNumberField(TEXT("nonFiniteFrame")), 0.);

        const TArray<float> A = {0.f, 0.f, 0.f, 0.f, .5f, .25f};
        const TArray<float> B = {1.f / 32768.f, 0.f, 0.f, 0.f, 0.f, 0.f};
        const auto Difference = Verification::CompareSignals(A, B);
        TestEqual(TEXT("Peak delta frame"), Difference->GetNumberField(TEXT("peakDeltaFrame")), 2.);
        TestEqual(TEXT("Pre-tail quantization"), Difference->GetNumberField(TEXT("maxAbsDeltaBeforeLastFrame")), 1. / 32768., 1.e-12);
        TestEqual(TEXT("Last-frame loss"), Difference->GetNumberField(TEXT("lastFrameMaxAbsDelta")), .5);
        TestEqual(TEXT("Count both channel failures once per frame"), Difference->GetNumberField(TEXT("framesOutsidePcm16Tolerance")), 1.);
        const TArray<float> Zeros = {0.f, 0.f};
        const TArray<float> Signed = {0.f, std::copysign(0.f, -1.f)};
        const auto BitDifference = Verification::CompareSignals(Zeros, Signed);
        TestFalse(TEXT("Signed zero differs bitwise"), BitDifference->GetBoolField(TEXT("bitIdentical")));
        TestEqual(TEXT("Signed zero has no audible error"), BitDifference->GetNumberField(TEXT("maxAbsDelta")), 0.);
        TestEqual(TEXT("Bitwise difference has a frame location"), BitDifference->GetNumberField(TEXT("firstMismatchFrame")), 0.);
        return !HasAnyErrors();
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVerifyNativeTimeline, "DreamSFX.Agent.Verification.NativeTimeline",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
    bool FVerifyNativeTimeline::RunTest(const FString&)
    {
        const auto Graph = Compile(*this);
        if (!Graph) return false;
        TestEqual(TEXT("Control rate"), V2::FGraphInstance::GetControlRate(Graph), 25);
        const auto Banks = V2::FGraphInstance::GetVoiceBankNames(Graph);
        TestTrue(TEXT("Bank names available before Prepare"), Banks.Num() == 1 && Banks[0] == TEXT("test"));
        const int32 Quantum = V2::FGraphInstance::GetQuantumFrames();
        auto* Async = IConsoleManager::Get().FindConsoleVariable(TEXT("au.MetaSound.EnableAsyncGeneratorBuilder"));
        const int32 Before = Async ? Async->GetInt() : -1;
        const FString Script = TEXT(R"({
          "backend":"both", "mode":"live","initialState":"idle","durationMs":680,
          "changes":[
            {"ms":53.2,"values":{"level":0.4,"side":-1}},
            {"ms":250.3,"values":{"side":1}},
            {"ms":445.2,"state":"mute"},
            {"ms":610.7,"stop":true}
          ],
          "expectStarts":{"test":1},
          "expect":[
            {"ms":[0,50],"silent":true},
            {"ms":[170,230],"leftOverRightDbMin":6,"minRmsDbfs":-30},
            {"ms":[370,435],"rightOverLeftDbMin":6,"minRmsDbfs":-30},
            {"ms":[580,610],"maxPeakDbfs":-65},
            {"ms":[620,680],"silent":true}
          ]
        })");
        for (int32 Rate : {44100, 48000, 96000})
        {
            auto Plan = Json(Script);
            Plan->SetNumberField(TEXT("sampleRate"), Rate);
            auto Report = MakeShared<FJsonObject>();
            TArray<float> Samples;
            FString Error;
            if (!Verify(Graph, Plan, {}, Report, Error, &Samples)) { AddError(Error); return false; }
            TestEqual(TEXT("Output window includes post-roll"), Samples.Num(), 2 * int32(FMath::RoundToInt(.68 * Rate)));
            TestTrue(TEXT("Native PCM agrees with Core"), Report->GetObjectField(TEXT("metaComparison"))->GetBoolField(TEXT("bitIdentical")));
            TestEqual(TEXT("Live graph stopped by caller"), Report->GetStringField(TEXT("endReason")), FString(TEXT("stop")));
            const auto& Rows = Report->GetArrayField(TEXT("trace"));
            if (!TestEqual(TEXT("Startup and four changes"), Rows.Num(), 5)) return false;
            const auto Command = Rows[1]->AsObject();
            const double Submitted = Command->GetNumberField(TEXT("submittedFrame"));
            const int32 Control = int32(Command->GetNumberField(TEXT("nextControlFrame")));
            TestTrue(TEXT("No early submission"), Submitted >= .0532 * Rate);
            TestTrue(TEXT("Control is read on or after transport, at an internal quantum"), Control >= Submitted && Control % Quantum == 0);
            V2::FGraphInstance Core;
            if (!Core.Prepare(Graph, Rate, Error)) { AddError(Error); return false; }
            TestEqual(TEXT("First tick at zero"), Core.GetNextControlFrame(), int64(0));
            float Pair[2];
            Core.Render(Pair, 1);
            TestEqual(TEXT("Buffered samples cannot be edited retrospectively"), Core.GetNextControlFrame(),
                int64(FMath::DivideAndRoundUp(Rate / 25, Quantum) * Quantum));
        }
        TestTrue(TEXT("No change to global builder settings"), !Async || Async->GetInt() == Before);
        return !HasAnyErrors();
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVerifyCompare, "DreamSFX.Agent.Verification.Compare",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
    bool FVerifyCompare::RunTest(const FString&)
    {
        const auto Graph = Compile(*this);
        if (!Graph) return false;
        const FString Folder = FPaths::ProjectSavedDir() / TEXT("Automation/DreamSFX") / FGuid::NewGuid().ToString();
        IFileManager& Files = IFileManager::Get();
        ON_SCOPE_EXIT
        {
            Files.Delete(*(Folder / TEXT("audition.wav")));
            Files.Delete(*(Folder / TEXT("compare.wav")));
            Files.DeleteDirectory(*Folder, false, false);
        };
        auto Request = Json(TEXT(R"({"backend":"both","compareInputs":{"level":0.2}})"));
        auto Report = MakeShared<FJsonObject>();
        FString Error;
        TArray<float> Direct, Replay;
        if (!Verify(Graph, Request, Folder, Report, Error, &Direct)) { AddError(Error); return false; }
        TestTrue(TEXT("Natural one-shot completion"), Report->GetBoolField(TEXT("naturallyFinished")));
        TestEqual(TEXT("One-shot duration"), Direct.Num(), 28800);
        TestTrue(TEXT("A/B uses two different signals"), !Report->GetObjectField(TEXT("comparison"))->GetBoolField(TEXT("bitIdentical")));
        const double A = Report->GetNumberField(TEXT("rms"));
        const double B = Report->GetObjectField(TEXT("alternate"))->GetNumberField(TEXT("rms"));
        TestTrue(TEXT("Halving the controlling level halves RMS"), A > .01 && FMath::Abs(B / A - .5) < .0001);
        for (const auto* Key : {TEXT("wavFile"), TEXT("compareWavFile")})
            TestEqual(TEXT("WAV with complete stereo PCM16"), Files.FileSize(*(Folder / Report->GetStringField(Key))),
                int64(44 + Direct.Num() * 2));
        Report = MakeShared<FJsonObject>();
        TestFalse(TEXT("Refuse overwriting files"), Verify(Graph, Request, Folder, Report, Error));
        TestEqual(TEXT("File collision"), Report->GetStringField(TEXT("code")), FString(TEXT("DSFX234")));
        Report = MakeShared<FJsonObject>();
        if (!Verify(Graph, Request, {}, Report, Error, &Replay)) { AddError(Error); return false; }
        TestTrue(TEXT("Deterministic replay"), Direct == Replay);

        // Zero is the DSL default. Supplying it explicitly disables the moving
        // audition expression, clearing the override restores that expression.
        Request = Json(TEXT(R"({
            "backend":"both","inputs":{"level":0},
            "changes":[{"ms":90,"clear":["level"]}],
            "expect":[{"ms":[0,70],"silent":true},{"ms":[200,290],"minRmsDbfs":-30}]
        })"));
        Report = MakeShared<FJsonObject>();
        if (!Verify(Graph, Request, {}, Report, Error)) { AddError(Error); return false; }
        return !HasAnyErrors();
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVerifyPlayerCapture, "DreamSFX.Agent.Verification.PlayerCapture",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
    bool FVerifyPlayerCapture::RunTest(const FString&)
    {
        const auto Graph = Compile(*this);
        if (!Graph) return false;
        FString Error;
        auto* Source = V2::BuildGraphPreview(Graph, Error);
        if (!Source) { AddError(Error); return false; }
        TArray<float> PCM;
        auto Report = MakeShared<FJsonObject>();
        if (!CapturePlayer(Source, 48000, 30000, PCM, Report, Error)) { AddError(Error); return false; }
        const int32 Block = int32(Report->GetObjectField(TEXT("performance"))->GetNumberField(TEXT("blockFrames")));
        if (!TestTrue(TEXT("Finite generator finishes within native padding"),
            Block > 0 && Report->GetBoolField(TEXT("generatorFinished")) && PCM.Num() / 2 >= 14400 &&
            PCM.Num() / 2 <= 14400 + Block)) return false;
        for (int32 I = 28800; I < PCM.Num(); ++I)
            if (!TestEqual(TEXT("Transport padding"), PCM[I], 0.f)) return false;

        const TArray<float> Natural = PCM;
        Report = MakeShared<FJsonObject>();
        if (!CapturePlayer(Source, 48000, 14400, PCM, Report, Error, {}, true)) { AddError(Error); return false; }
        TestTrue(TEXT("End probe does not extend PCM"), PCM.Num() == 28800 &&
            FMemory::Memcmp(PCM.GetData(), Natural.GetData(), 28800 * sizeof(float)) == 0);
        TestTrue(TEXT("End probe sees natural completion"), Report->GetBoolField(TEXT("generatorFinished")));
        TestEqual(TEXT("End probe sees no extra signal"), Report->GetNumberField(TEXT("postRollPeak")), 0.);
        TestEqual(TEXT("Probe excluded from callback timing"),
            Report->GetObjectField(TEXT("performance"))->GetNumberField(TEXT("blocks")), double(FMath::DivideAndRoundUp(14400, Block)));

        Report = MakeShared<FJsonObject>();
        TArray<FAudioParameter> Inputs;
        Inputs.Emplace(TEXT("Loop"), true);
        if (!CapturePlayer(Source, 48000, 30007, PCM, Report, Error, MoveTemp(Inputs), true)) { AddError(Error); return false; }
        TestFalse(TEXT("Looping source remains active at measurement limit"), Report->GetBoolField(TEXT("generatorFinished")));
        TestTrue(TEXT("Probe detects extra signal from an active loop"), Report->GetNumberField(TEXT("probeFrames")) == Block &&
            Report->GetNumberField(TEXT("postRollPeak")) > .01);
        TestEqual(TEXT("Partial final native block is bounded"), PCM.Num(), 60014);
        const auto Request = Json(TEXT(R"({"expect":[{"ms":[410,550],"minRmsDbfs":-40}]})"));
        if (!AnalyzeStereo(PCM, 48000, Request, MakeShared<FJsonObject>(), Error)) { AddError(Error); return false; }
        return !HasAnyErrors();
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVerifyBackground, "DreamSFX.Agent.Verification.Background",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
    bool FVerifyBackground::RunTest(const FString&)
    {
        // Exercise generated buffers and a CPU convolution factory off the game
        // thread. Only the immutable compiler output crosses the thread boundary.
        const auto Built = V2::FGraphCompiler::Compile(TEXT(R"(sound test.background
preview .3 s
input gainBy range 0 1 default .1
resources { hall=impulse.room(.15s) }
bus test {
    sine(hz=413) -> room(ir=hall) -> out=gain(level=gainBy)
}
output test.out
)"));
        if (!Built.Graph)
        {
            for (const auto& Issue : Built.Errors) AddError(Issue.Pointer + TEXT(" ") + Issue.Message);
            return false;
        }
        const FString Query = TEXT(R"({"compareInputs":{"gainBy":0.05},"expect":[{"ms":[10,250],"silent":false}]})");
        auto Progress = MakeShared<FRenderProgress>();
        auto Cancelled = MakeShared<FRenderProgress>();
        TestTrue(TEXT("Cancel before worker dispatch"), Cancelled->RequestCancel());
        struct FAnswer
        {
            bool bOffThread = false, bPassed = false, bCompared = false;
            FString Error, Code;
            TArray<float> PCM;
        };
        auto Run = [Query, Graph = Built.Graph](TSharedRef<FRenderProgress> Shared)
        {
            FAnswer Answer;
            Answer.bOffThread = !IsInGameThread();
            auto Report = MakeShared<FJsonObject>();
            Answer.bPassed = Verify(Graph, Json(Query), {}, Report, Answer.Error, &Answer.PCM, &Shared.Get());
            Answer.bCompared = Report->HasField(TEXT("comparison"));
            Report->TryGetStringField(TEXT("code"), Answer.Code);
            return Answer;
        };
        auto Future = Async(EAsyncExecution::ThreadPool, [Run, Progress]() { return Run(Progress); });
        auto Abort = Async(EAsyncExecution::ThreadPool, [Run, Cancelled]() { return Run(Cancelled); });
        TArray<float> Baseline;
        FString Error;
        if (!Verify(Built.Graph, Json(Query), {}, MakeShared<FJsonObject>(), Error, &Baseline))
        {
            AddError(Error);
            return false;
        }
        if (!TestTrue(TEXT("No wait on the game thread from worker code"),
            Future.WaitFor(FTimespan::FromSeconds(10.)) && Abort.WaitFor(FTimespan::FromSeconds(10.)))) return false;
        const FAnswer Rendered = Future.Get();
        const FAnswer Stopped = Abort.Get();
        if (!Rendered.bPassed) AddError(Rendered.Error);
        TestTrue(TEXT("Concurrent worker A/B and local render agree"),
            Rendered.bOffThread && Rendered.bPassed && Rendered.bCompared && Rendered.PCM == Baseline);
        TestEqual(TEXT("A/B reaches combined 100 percent"), Progress->Percent.Load(), 100);
        TestFalse(TEXT("Commit wins over a late cancellation"), Progress->RequestCancel());
        TestTrue(TEXT("Cancelled worker yields no bakeable PCM"),
            Stopped.bOffThread && !Stopped.bPassed && Stopped.PCM.IsEmpty() && Stopped.Code == TEXT("DSFX244") &&
            Cancelled->Percent.Load() < 100);
        FRenderProgress Unsupported;
        auto Report = MakeShared<FJsonObject>();
        TestFalse(TEXT("Native capture cannot use the worker path"), Verify(Built.Graph, Json(TEXT(R"({"backend":"both"})")),
            {}, Report, Error, nullptr, &Unsupported));
        TestEqual(TEXT("Native request rejected before graph creation"), Report->GetStringField(TEXT("code")), FString(TEXT("DSFX240")));
        return !HasAnyErrors();
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVerifyInterleave, "DreamSFX.Agent.Verification.Interleave",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
    bool FVerifyInterleave::RunTest(const FString&)
    {
        const auto Source = Compile(*this);
        if (!Source) return false;
        auto Graph = MakeShared<V2::FGraphIR, ESPMode::ThreadSafe>(*Source);
        // End on a partial quantum with the original release ramp already active.
        Graph->DurationSeconds = .30031;
        Graph->VoiceTailSeconds = .002;
        for (int32 Rate : {44100, 48000, 96000})
        {
            const auto Pull = [&](bool bSingle, TArray<float>& Output)
            {
                V2::FGraphInstance Instance;
                FString Error;
                if (!Instance.Prepare(Graph, Rate, Error)) { AddError(Error); return false; }
                if (!Instance.SetInput(TEXT("side"), .37)) return false;
                constexpr int32 Sizes[] = {3, 4, 5, 17, 31, 87, 128, 255, 480, 257};
                int32 Index = 0;
                alignas(16) float Buffer[2 + 2 * 480];
                while (!Instance.IsFinished())
                {
                    const int32 Count = bSingle ? 1 : Sizes[Index++ % UE_ARRAY_COUNT(Sizes)];
                    Buffer[0] = Buffer[2 * Count + 1] = 42.f;
                    // Offset the destination to force unaligned stores.
                    const int32 Used = Instance.Render(Buffer + 1, Count);
                    if (Buffer[0] != 42.f || Buffer[2 * Count + 1] != 42.f || Instance.HasRenderError() ||
                        (Used != Count && !Instance.IsFinished())) return false;
                    for (int32 I = Used * 2; I < Count * 2; ++I)
                        if (Buffer[I + 1] != 0.f) return false;
                    Output.Append(Buffer + 1, Used * 2);
                }
                return !Output.IsEmpty();
            };
            TArray<float> Scalar, Mixed;
            if (!TestTrue(TEXT("Scalar and irregular pulls respect buffer boundaries"), Pull(true, Scalar) && Pull(false, Mixed)))
                return false;
            bool bStereo = false;
            for (int32 I = 0; I < Scalar.Num(); I += 2) bStereo |= Scalar[I] != Scalar[I + 1];
            TestTrue(TEXT("Asymmetric signal distinguishes the two channels"), bStereo);
            TestTrue(TEXT("SIMD, unaligned partial pulls and fade agree with single-sample reads"),
                Verification::CompareSignals(Scalar, Mixed)->GetBoolField(TEXT("bitIdentical")));
        }
        return !HasAnyErrors();
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVerifyInvalidOutput, "DreamSFX.Agent.Verification.NonFinite",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
    bool FVerifyInvalidOutput::RunTest(const FString&)
    {
        // Each multiplier is legal on its own. The cascade overflows float.
        const auto Built = V2::FGraphCompiler::Compile(TEXT(R"(sound test.overflow
preview .12 s
bus test {
    sine(hz=500) -> g1=gain(level=100000) -> g2=gain(level=100000) -> g3=gain(level=100000) -> g4=gain(level=100000) -> g5=gain(level=100000) -> g6=gain(level=100000) -> g7=gain(level=100000) -> g8=gain(level=100000) -> g9=gain(level=100000)
}
output test.g9
)"));
        if (!TestTrue(TEXT("Overflow fixture compiles"), Built.Graph.IsValid())) return false;
        V2::FGraphInstance Core;
        FString Error;
        if (!Core.Prepare(Built.Graph, 48000, Error)) { AddError(Error); return false; }
        float Samples[64];
        Core.Render(Samples, 32);
        for (float V : Samples) if (!TestTrue(TEXT("Playback remains finite"), FMath::IsFinite(V))) return false;
        const int64 First = Core.GetFirstNonFiniteFrame();
        TestTrue(TEXT("Overflow recorded before sanitization"), Core.HasRenderError() && First >= 0 && First < 32);
        Core.Restart();
        TestTrue(TEXT("Restart clears error status"), !Core.HasRenderError() && Core.GetFirstNonFiniteFrame() == INDEX_NONE);
        for (int32 Frame = 0; Frame < 32; ++Frame)
        {
            Core.Render(Samples, 1);
            if (!TestTrue(TEXT("One-frame reads remain finite"), FMath::IsFinite(Samples[0]) && FMath::IsFinite(Samples[1])))
                return false;
        }
        TestEqual(TEXT("The first invalid frame is independent of pull size"), Core.GetFirstNonFiniteFrame(), First);
        auto Report = MakeShared<FJsonObject>();
        auto Request = Json(TEXT(R"({"expect":[{"ms":[0,120],"silent":true}]})"));
        TestFalse(TEXT("A silent expectation cannot mask overflow"), Verify(Built.Graph, Request, {}, Report, Error));
        TestEqual(TEXT("Verification reports the same offending frame"), Report->GetNumberField(TEXT("nonFiniteFrame")), double(First));
        TestEqual(TEXT("Render error code"), Report->GetStringField(TEXT("code")), FString(TEXT("DSFX231")));
        return !HasAnyErrors();
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVerifyValidation, "DreamSFX.Agent.Verification.Validation",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
    bool FVerifyValidation::RunTest(const FString&)
    {
        const auto Graph = Compile(*this);
        if (!Graph) return false;
        FString Error;
        auto Reject = [&](const TCHAR* Text, const TCHAR* Code)
        {
            TArray<float> Output = {1.f, 1.f};
            auto Report = MakeShared<FJsonObject>();
            const bool bPassed = Verify(Graph, Json(Text), {}, Report, Error, &Output);
            FString Actual;
            Report->TryGetStringField(TEXT("code"), Actual);
            TestTrue(FString::Printf(TEXT("Rejected with %s and no bake data: %s (%s)"), Code, Text, *Error),
                !bPassed && Actual == Code && !Error.IsEmpty() && Output.IsEmpty());
        };
        for (const TCHAR* Text : {
            TEXT(R"({"mode":"live","durationMs":500})"),
            TEXT(R"({"mode":"live","initialState":"idle"})"),
            TEXT(R"({"initialState":"idle"})"),
            TEXT(R"({"durationMs":150001})"),
            TEXT(R"({"sampleRate":48000.5})"),
            TEXT(R"({"sampleRate":"48000"})"),
            TEXT(R"({"inputs":{"level":1.1}})"),
            TEXT(R"({"inputs":{"level":"0"}})"),
            TEXT(R"({"inputs":{"unknown":0}})"),
            TEXT(R"({"inputs":{"level":0},"changes":[{"ms":0,"values":{"level":1}}]})"),
            TEXT(R"({"changes":[{"ms":10,"clear":["side"],"values":{"side":0}}]})"),
            TEXT(R"({"changes":[{"ms":10,"stop":true},{"ms":11,"values":{"level":1}}]})"),
            TEXT(R"({"changes":[{"ms":42,"values":{"level":1}},{"ms":42,"values":{"side":1}}]})"),
            TEXT(R"({"expect":[{"ms":[0,310],"silent":false}]})"),
            TEXT(R"({"expect":[]})"),
            TEXT(R"({"expectStarts":{}})"),
            TEXT(R"({"expectStarts":{"level":0}})"),
            TEXT(R"({"expect":[{"ms":[0,150],"typo":1}]})"),
            TEXT(R"({"mode":"live","durationMs":300,"initialState":"idle","changes":[{"ms":5,"state":"mute"},{"ms":6,"state":"idle"}]})"),
            TEXT(R"({"durationMs":8000,"windowMs":10})")
        }) Reject(Text, TEXT("DSFX240"));
        Reject(TEXT(R"({"inputs":{"level":0}})"), TEXT("DSFX232"));
        Reject(TEXT(R"({"inputs":{"level":0},"expect":[{"ms":[0,100],"silent":true}]})"), TEXT("DSFX232"));
        Reject(TEXT(R"({"expectStarts":{"test":0}})"), TEXT("DSFX243"));
        Reject(TEXT(R"({"expect":[{"ms":[0,100],"maxRmsDbfs":-80}]})"), TEXT("DSFX243"));
        auto Report = MakeShared<FJsonObject>();
        auto Multiple = Json(TEXT(R"({"expect":[{"ms":[0,100],"silent":true}],"expectStarts":{"test":0}})"));
        TestFalse(TEXT("Multiple assertions fail"), Verify(Graph, Multiple, {}, Report, Error));
        TestTrue(TEXT("Both window and bank failures are reported"),
            Report->HasField(TEXT("firstFailedWindow")) && Report->HasField(TEXT("voiceAssertions")));
        Report = MakeShared<FJsonObject>();
        TestFalse(TEXT("Unexpected silent variant fails"), Verify(Graph, Json(TEXT(R"({"compareInputs":{"level":0}})")), {}, Report, Error));
        TestTrue(TEXT("Failed alternate retains comparable evidence"),
            Report->HasField(TEXT("comparison")) && Report->GetObjectField(TEXT("alternate"))->GetBoolField(TEXT("silent")));
        Report = MakeShared<FJsonObject>();
        auto Quiet = Json(TEXT(R"({"inputs":{"level":0},"expect":[{"ms":[0,300],"silent":true}]})"));
        TestTrue(TEXT("Intentional full silence is testable"), Verify(Graph, Quiet, {}, Report, Error));
        return !HasAnyErrors();
    }
}
#endif
