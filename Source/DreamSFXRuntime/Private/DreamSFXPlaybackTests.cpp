#include "DreamSFXPlaybackSubsystem.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "AudioParameter.h"
#include "Components/AudioComponent.h"
#include "DreamSFXGraphAsset.h"
#include "DreamSFXGraphCompiler.h"
#include "DreamSFXPlaybackParams.h"
#include "DreamSFXWavePlayerData.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/PackageName.h"
#include "Sound/SoundWaveProcedural.h"

namespace DreamSFX::PlaybackTests
{
    struct FTestWorld
    {
        UWorld* World;
        explicit FTestWorld(bool bAudio)
        {
            FWorldInitializationValues Options;
            Options.AllowAudioPlayback(bAudio).CreateNavigation(false).CreateAISystem(false)
                .ShouldSimulatePhysics(false).CreateFXSystem(false).SetTransactional(false);
            World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Options);
        }
        ~FTestWorld() { if (World) World->DestroyWorld(false); }
        UDreamSFXPlaybackSubsystem* Player() const { return World ? World->GetSubsystem<UDreamSFXPlaybackSubsystem>() : nullptr; }
    };

    static USoundWaveProcedural* SilentSource()
    {
        auto* Wave = NewObject<USoundWaveProcedural>();
        Wave->SetSampleRate(48000);
        Wave->NumChannels = 1;
        Wave->Duration = 3.f;
        Wave->bLooping = false;
        TArray<uint8> Silence;
        Silence.SetNumZeroed(3 * 48000 * sizeof(int16));
        Wave->QueueAudio(Silence.GetData(), Silence.Num());
        return Wave;
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPlaybackControls, "DreamSFX.Runtime.PlaybackControls",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

    bool FPlaybackControls::RunTest(const FString&)
    {
        const auto Compiled = V2::FGraphCompiler::Compile(TEXT(
            "sound test.controls\npreview .1 s\ninput level range 0 1 default 0\n"
            "audition { level=.65 }\nbus bed { tone=sine(hz=200) -> amp=gain(level=0) }\n"
            "state idle { tick step }\nrule step { bed.amp:level=target(level,.01) at now }\noutput bed.amp\n"));
        if (!TestTrue(TEXT("Compile input with moving audition"), Compiled.Graph.IsValid())) return false;
        auto* Audio = NewObject<UAudioComponent>();
        auto* Sound = SilentSource();
        NewObject<UDreamSFXGraphAsset>(Sound, TEXT("DreamSFXGraph"))->Initialize(Compiled.Graph, false);
        Audio->SetSound(Sound);
        FString Error;
        auto Submit = [&](const TArray<FDreamSFXValue>& Values, const TArray<FName>& Clear, FName State = NAME_None)
        {
            FDreamSFXPlaybackResult R;
            R.bAccepted = Playback::Apply(Audio, Compiled.Graph, Values, State, Clear, Error, &R);
            return R;
        };
        const auto Clamped = Submit({{TEXT("level"), 2.f}}, {}, TEXT("idle"));
        TestTrue(TEXT("Report both requested and clamped values"), Clamped.bAccepted &&
            Clamped.Applied.Num() == 1 && Clamped.Applied[0].Value == 1.f &&
            Clamped.Clamped.Num() == 1 && Clamped.Clamped[0].Value == 2.f);
        const auto Invalid = Submit({{TEXT("level"), .5f}}, {TEXT("level")});
        TestTrue(TEXT("Reject conflicting clear atomically"), !Invalid.bAccepted &&
            Invalid.Code == TEXT("DuplicateInput") && Invalid.Applied.IsEmpty());
        auto CheckLevel = [&](float Expected)
        {
            const auto* Item = Audio->GetInstanceParameters().FindByPredicate([](const auto& P) { return P.ParamName == TEXT("level"); });
            return Item && Item->FloatParam == Expected;
        };
        TestTrue(TEXT("Invalid batch did not touch the component"), CheckLevel(1.f));
        TestTrue(TEXT("Manual zero overrides audition"), Submit({{TEXT("level"), 0.f}}, {}).bAccepted && CheckLevel(0.f));
        const float Automatic = Compiled.Graph->Inputs[0].MetaSoundDefault();
        TestTrue(TEXT("Clear restores audition sentinel"), Submit({}, {TEXT("level")}).bAccepted && Automatic != 0.f && CheckLevel(Automatic));
        TestTrue(TEXT("Unknown clear rejected"), Submit({}, {TEXT("typo")}).Code == TEXT("UnknownInput"));
        TestTrue(TEXT("Unknown state rejected"), Submit({}, {}, TEXT("typo")).Code == TEXT("UnknownState"));
        TestTrue(TEXT("Reject non-finite inputs"), Submit({{TEXT("level"), std::numeric_limits<float>::quiet_NaN()}}, {}).Code == TEXT("NonFiniteInput"));
        return !HasAnyErrors();
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPlaybackLifecycle, "DreamSFX.Runtime.PlaybackLifecycle",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

    bool FPlaybackLifecycle::RunTest(const FString&)
    {
        FTestWorld A(false), B(false);
        auto* S = A.Player();
        if (!TestNotNull(TEXT("Game world subsystem"), S) || !TestNotNull(TEXT("Independent game world"), B.Player())) return false;
        FDreamSFXPlayRequest R;
        TestTrue(TEXT("Missing source"), S->PlayOneShot(R).Code == TEXT("InvalidSource"));
        R.Source = SilentSource();
        TestTrue(TEXT("No implicit live state"), S->StartLive(R, NAME_None).Code == TEXT("MissingState"));
        TestTrue(TEXT("Sustained sound needs owner"), S->StartLoop(R).Code == TEXT("MissingOwner"));
        R.Owner = B.Player();
        TestTrue(TEXT("No crossing worlds"), S->PlayOneShot(R).Code == TEXT("WrongOwner"));
        R.Owner = S;
        TestTrue(TEXT("Do not mutate shared asset into loop"), S->StartLoop(R).Code == TEXT("MissingLoop") && !R.Source->IsLooping());
        TestTrue(TEXT("Samples cannot accept live controls"), S->StartLive(R, TEXT("idle")).Code == TEXT("MissingGraph"));
        R.Gain = -1.f;
        TestTrue(TEXT("Reject bad gain"), S->PlayOneShot(R).Code == TEXT("InvalidSettings"));
        R.Gain = 1.f;
        TestFalse(TEXT("Reject unbounded retention"), S->SetBudgets(1, 1000));
        TestTrue(TEXT("Disable playback"), S->SetBudgets(0, 0));
        TestTrue(TEXT("Budget denial observable"), S->PlayOneShot(R).Code == TEXT("VoiceBudget") && S->GetStats().BudgetRejected == 1);
        TestTrue(TEXT("Independent budgets"), S->SetBudgets(1, 2));
        const auto First = S->PlayOneShot(R);
        TestTrue(TEXT("No silent success in disabled world"), !First.bAccepted && First.Code == TEXT("NoAudioDevice"));
        TestTrue(TEXT("Terminal reason observable"), S->Inspect(First.Handle).bTerminal && S->Inspect(First.Handle).Code == First.Code);
        TestTrue(TEXT("Repeated stop is harmless"), S->Stop(First.Handle).bAccepted && S->Stop(First.Handle).bAccepted);
        const auto Second = S->PlayOneShot(R);
        TestTrue(TEXT("A recycled slot gets a new identity"), First.Handle.Slot == Second.Handle.Slot &&
            First.Handle.Generation != Second.Handle.Generation);
        TestFalse(TEXT("Stale update denied"), S->Update(First.Handle, {}).bAccepted);
        TestFalse(TEXT("Wrong world cannot stop a sound"), B.Player()->Stop(First.Handle).bAccepted);
        TestTrue(TEXT("No components allocated on failed activation"), S->GetStats().ComponentsCreated == 0);
        TestTrue(TEXT("No invalid preload path"), S->Preload(TEXT("../escape")) == EDreamSFXPreloadState::Failed);
        const auto Since = S->GetStats().LastSequence;
        for (int32 I = 0; I < 270; ++I) S->PlayOneShot(R);
        const auto Events = S->GetEventsSince(Since);
        TestTrue(TEXT("Bounded event ring is chronological"), Events.Num() == 256 && Events[0].Sequence == Since + 15 &&
            Events.Last().Sequence == Since + 270 && S->GetEventsSince(Events.Last().Sequence).IsEmpty());
        TestTrue(TEXT("Bounded terminal history"), S->ListPlaybacks(true).Num() == 64 &&
            S->ListPlaybacks().IsEmpty() && S->Inspect(First.Handle).State == EDreamSFXPlaybackState::Unknown);

        // A real soft reference, never a missing asset. Some projects preload this sound.
        R = {};
        R.SoftSource = TSoftObjectPtr<USoundBase>(FSoftObjectPath(TEXT("/Engine/EngineSounds/WhiteNoise.WhiteNoise")));
        if (!R.SoftSource.IsValid())
        {
            R.Owner = S;
            R.Key = TEXT("cold");
            const auto Pending = S->PlayOneShot(R);
            TestTrue(TEXT("Async load has its own handle"), Pending.bAccepted && Pending.Code == TEXT("Loading"));
            const auto Retry = S->PlayOneShot(R);
            TestTrue(TEXT("Keyed retry does not allocate"), Retry.Handle == Pending.Handle && Retry.Code == TEXT("Existing"));
            TestTrue(TEXT("Cold control updates are explicit"), S->Update(Pending.Handle, {{TEXT("level"), .45f}}).Code == TEXT("Queued"));
            TestTrue(TEXT("Cancellation wins"), S->Stop(Pending.Handle).Code == TEXT("Cancelled"));
            S->Tick(0.f);
            TestTrue(TEXT("Cannot launch after cancel"), S->Inspect(Pending.Handle).State == EDreamSFXPlaybackState::Cancelled &&
                S->GetStats().Loading == 0 && S->GetStats().ComponentsCreated == 0);
        }
        else AddInfo(TEXT("WhiteNoise already resident, deferred-cancel path omitted."));
        TestTrue(TEXT("Preload has its own lease"), S->PreloadAsset(R.SoftSource) != EDreamSFXPreloadState::Failed &&
            S->GetStats().Preloads == 1 && S->ReleasePreloadedAsset(R.SoftSource) && S->GetStats().Preloads == 0);
        return !HasAnyErrors();
    }

    // The world is isolated from PIE, but uses the engine's actual main device.
    // Queue silent buffers so this test never changes device or speaker settings.
    class FPlaybackDeviceCommand final : public IAutomationLatentCommand
    {
        FAutomationTestBase& Test;
        FTestWorld Fixture{true};
        int32 Stage = 0;
        double Deadline = 0.;
        FDreamSFXHandle A, B, C;
        uint64 OldComponent = 0;

    public:
        explicit FPlaybackDeviceCommand(FAutomationTestBase& InTest) : Test(InTest) {}

        bool Update() override
        {
            auto* S = Fixture.Player();
            if (!Test.TestNotNull(TEXT("Game world subsystem"), S)) return true;
            S->Tick(0.f);
            if (Stage == 0)
            {
                if (!Fixture.World->GetAudioDeviceRaw())
                {
                    if (FParse::Param(FCommandLine::Get(), TEXT("DreamSFXRequireAudio")))
                        Test.AddError(TEXT("No audio device under -DreamSFXRequireAudio."));
                    else Test.AddInfo(TEXT("No audio device. PlaybackDevice skipped. Use -DreamSFXRequireAudio for hardware coverage."));
                    return true;
                }
                S->SetBudgets(2, 1);
                FDreamSFXPlayRequest R;
                R.Source = SilentSource();
                R.Owner = S;
                R.Spatial = EDreamSFXSpatialMode::World;
                const auto First = S->PlayOneShot(R);
                A = First.Handle;
                R.Source = SilentSource();
                const auto Second = S->PlayOneShot(R);
                B = Second.Handle;
                if (!Test.TestTrue(TEXT("Two independent activations"), First.bAccepted && Second.bAccepted &&
                    S->GetStats().Active == 2 && S->GetComponent(A) && S->GetComponent(B) && S->GetComponent(A) != S->GetComponent(B))) return true;
                OldComponent = S->GetComponent(A)->GetAudioComponentID();
                Test.TestTrue(TEXT("Third voice blocked even with empty idle pool"), S->PlayOneShot(R).Code == TEXT("VoiceBudget"));
                Test.TestTrue(TEXT("Change position"), S->SetLocation(A, FVector(20., 10., 5.)).bAccepted);
                Test.TestTrue(TEXT("Change gain and pitch"), S->SetGain(A, .25f).bAccepted && S->SetPitch(A, .8f).bAccepted);
                Test.TestTrue(TEXT("Pause does not equal completion"), S->SetPaused(A, true).bAccepted &&
                    S->Inspect(A).State == EDreamSFXPlaybackState::Paused && S->GetStats().Paused == 1);
                S->Stop(A);
                Test.TestTrue(TEXT("Only stop A"), S->Inspect(A).bTerminal && S->Inspect(B).bActive);
                Deadline = FPlatformTime::Seconds() + 5.;
                Stage = 1;
                return false;
            }
            if (FPlatformTime::Seconds() >= Deadline)
            {
                Test.AddError(FString::Printf(TEXT("Audio completion timeout at stage %d."), Stage));
                return true;
            }
            if (Stage == 1)
            {
                if (S->GetStats().Idle == 0) return false;
                FDreamSFXPlayRequest R;
                R.Source = SilentSource();
                // Outside PIE the editor advances only UI audio. Use the same
                // device path as a pause-menu sound and require a real finish.
                R.bUISound = true;
                const auto Third = S->PlayOneShot(R);
                C = Third.Handle;
                const auto* Audio = S->GetComponent(C);
                if (!Test.TestTrue(TEXT("Same component, new handle"), Third.bAccepted && C.Slot == A.Slot &&
                    C.Generation != A.Generation && Audio && Audio->GetAudioComponentID() == OldComponent)) return true;
                Test.TestTrue(TEXT("Pool cleared gain, pitch, pause, position and spatial mode"),
                    Audio->VolumeMultiplier == 1.f && Audio->PitchMultiplier == 1.f &&
                    Audio->bIsUISound && !Audio->bAllowSpatialization && Audio->GetComponentLocation().IsZero() &&
                    Audio->GetPlayState() == EAudioComponentPlayState::Playing);
                Test.TestTrue(TEXT("Late commands do not affect reused component"), S->Stop(A).bAccepted &&
                    !S->SetPaused(A, true).bAccepted && !S->SetGain(A, 0.f).bAccepted && S->Inspect(C).bActive);
                S->Stop(B);
                S->Stop(C, .04f);
                Test.TestTrue(TEXT("Fading holds the slot"), S->GetStats().FadingOut == 1 &&
                    !S->Update(C, {}).bAccepted && S->Stop(C, .04f).bAccepted);
                Stage = 2;
                return false;
            }
            if (Stage == 2)
            {
                const auto Final = S->Inspect(C);
                if (!Final.bTerminal) return false;
                Test.TestEqual(TEXT("Fade completed without timeout"), Final.Code, FName(TEXT("Stopped")));
                Test.TestTrue(TEXT("No active components"), S->GetStats().Active == 0 && S->ListPlaybacks().IsEmpty());
                Test.TestTrue(TEXT("Idle and drain share retention budget"), S->GetStats().Idle + S->GetStats().Draining <= 1);
                S->SetBudgets(1, 1);
                FDreamSFXPlayRequest Loop;
                Loop.Owner = NewObject<UDreamSFXGraphAsset>(Fixture.World);
                auto* Wave = SilentSource();
                Wave->bLooping = true;
                Loop.Source = Wave;
                Test.TestTrue(TEXT("Looping assets require explicit mode"), S->PlayOneShot(Loop).Code == TEXT("NotFinite"));
                const auto Old = S->StartLoop(Loop);
                if (!Test.TestTrue(TEXT("Start native looping sound"), Old.bAccepted)) return true;
                S->Stop(Old.Handle, .1f);
                S->Stop(Old.Handle);
                Wave = SilentSource();
                Wave->bLooping = true;
                Loop.Source = Wave;
                const auto Replacement = S->StartLoop(Loop);
                if (!Test.TestTrue(TEXT("Same-frame replacement keeps the registered pool bounded"),
                    Replacement.bAccepted && S->GetStats().Registered == 1 && S->GetStats().Active == 1 &&
                    S->Stop(Old.Handle).bAccepted && S->Inspect(Replacement.Handle).bActive)) return true;
                Loop.Owner->MarkAsGarbage();
                S->Tick(0.f);
                Test.TestTrue(TEXT("Owner expires during a loop"), S->Inspect(Replacement.Handle).Code == TEXT("OwnerEnded") &&
                    S->GetStats().Active == 0);
                FDreamSFXPlayRequest Interrupted;
                Interrupted.Source = SilentSource();
                const auto Lost = S->PlayOneShot(Interrupted);
                UAudioComponent* Component = S->GetComponent(Lost.Handle);
                if (!Test.TestNotNull(TEXT("Playback available before external teardown"), Component)) return true;
                Component->DestroyComponent();
                S->Tick(0.f);
                Test.TestTrue(TEXT("Destruction does not leave stale component ownership"),
                    S->Inspect(Lost.Handle).bTerminal && S->GetStats().Registered == 0);
                const FName Id(TEXT("cistern.bed"));
                if (!FPackageName::DoesPackageExist(V2::GraphPackageName(Id)))
                {
                    Test.AddInfo(TEXT("No optional cistern.bed asset. Verified generic component playback."));
                    return true;
                }
                FDreamSFXPlayRequest R;
                R.Owner = S;
                R.SoundId = Id;
                R.bUISound = true;
                R.Key = TEXT("test.water");
                R.Values = {{TEXT("level"), 0.f}};
                const auto Live = S->StartLive(R, TEXT("idle"));
                if (!Test.TestTrue(TEXT("Real graph request accepted"), Live.bAccepted)) return true;
                A = Live.Handle;
                Test.TestTrue(TEXT("Keyed start is idempotent"), S->StartLive(R, TEXT("idle")).Handle == A);
                Deadline = FPlatformTime::Seconds() + 10.;
                Stage = 3;
                return false;
            }
            const auto Info = S->Inspect(A);
            if (Info.State == EDreamSFXPlaybackState::Loading) return false;
            if (!Test.TestTrue(TEXT("Live MetaSound active"), Info.bActive && Info.GraphState == TEXT("idle")))
            {
                Test.AddError(Info.Code.ToString() + TEXT(" ") + Info.Message);
                return true;
            }
            const auto Clamped = S->Update(A, {{TEXT("side"), 2.f}});
            Test.TestTrue(TEXT("Graph receipt clamps side"), Clamped.bAccepted && Clamped.Clamped.Num() == 1 &&
                Clamped.Applied.Num() == 1 && Clamped.Applied[0].Value == 1.f);
            Test.TestTrue(TEXT("Live rejects invalid update"), !S->Update(A, {{TEXT("side"), 0.f}, {TEXT("missing"), 1.f}}).bAccepted &&
                S->Inspect(A).Overrides.Num() == 2 && S->Inspect(A).Overrides[1].Value == 1.f);
            Test.TestTrue(TEXT("Explicit clear restores graph default"), S->Update(A, {}, NAME_None, {TEXT("side")}).bAccepted &&
                S->Inspect(A).Overrides.Num() == 1);
            S->Stop(A);
            Test.AddInfo(TEXT("Validated actual cistern.bed graph with live parameter receipts."));
            return true;
        }
    };

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FPlaybackDevice, "DreamSFX.Runtime.PlaybackDevice",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

    bool FPlaybackDevice::RunTest(const FString&)
    {
        FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FPlaybackDeviceCommand>(*this));
        return true;
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWaveControls, "DreamSFX.Runtime.WaveControls",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

    bool FWaveControls::RunTest(const FString&)
    {
        FString WavePath, Dry, Filter;
        FParse::Value(FCommandLine::Get(), TEXT("DreamSFXTestWave="), WavePath);
        FParse::Value(FCommandLine::Get(), TEXT("DreamSFXTestPlayer="), Dry);
        FParse::Value(FCommandLine::Get(), TEXT("DreamSFXTestFilter="), Filter);
        if (Dry.IsEmpty() && Filter.IsEmpty())
        {
            AddInfo(TEXT("WaveControls skipped. Supply -DreamSFXTestPlayer= or -DreamSFXTestFilter= with a generated player asset."));
            return true;
        }
        FTestWorld TestWorld(true);
        auto* S = TestWorld.Player();
        if (!TestNotNull(TEXT("Playback subsystem"), S)) return false;
        if (!TestNotNull(TEXT("Audio device required for WaveControls"), TestWorld.World->GetAudioDeviceRaw())) return false;
        FDreamSFXPlayRequest R;
        R.Owner = S;
        R.bUISound = true;
        R.Gain = .0001f;
        if (!WavePath.IsEmpty())
        {
            R.Source = LoadObject<USoundBase>(nullptr, *WavePath);
            if (!TestNotNull(TEXT("Load recording"), R.Source.Get())) return false;
            auto Direct = S->PlayOneShot(R);
            TestTrue(TEXT("Play raw wave without a player"), Direct.bAccepted && !S->Inspect(Direct.Handle).bWavePlayer);
            S->Stop(Direct.Handle);
            R.Values = {{TEXT("PitchSemitones"), 3.f}};
            TestTrue(TEXT("No false acceptance of unsupported controls on raw Wave"), S->PlayOneShot(R).Code == TEXT("MissingGraph"));
        }
        for (const FString* Path : {&Dry, &Filter})
        {
            if (Path->IsEmpty()) continue;
            const bool bFilter = Path == &Filter;
            R.Source = LoadObject<USoundBase>(nullptr, **Path);
            const auto* Player = Playback::WavePlayerOf(R.Source.Get());
            if (!TestTrue(TEXT("Saved wrapped asset retains the correct marker"), Player && (Player->LowpassHz > 0.f) == bFilter))
                return false;
            R.Values = {{TEXT("StartSeconds"), 1.e10f}};
            TestTrue(TEXT("Seek beyond the clip rejected before playback"), S->PlayOneShot(R).Code == TEXT("InputOutOfRange"));
            R.Values = {{TEXT("PitchSemitones"), 36.f}, {TEXT("StartSeconds"), 0.f},
                {TEXT("LoopStartSeconds"), 0.f}, {TEXT("LoopDurationSeconds"), -1.f}};
            if (bFilter) R.Values.Add({TEXT("LowpassHz"), 2.f});
            TestTrue(TEXT("One-shot declines loop point overrides"), S->PlayOneShot(R).Code == TEXT("NotLoop"));
            const auto Started = S->StartLoop(R);
            if (!TestTrue(TEXT("Managed Wave Player loop accepted"), Started.bAccepted))
            {
                AddError(Started.Code.ToString() + TEXT(" ") + Started.Message);
                return false;
            }
            const FDreamSFXHandle H = Started.Handle;
            TestTrue(TEXT("Clamped numeric controls and marker"), Started.Applied.Num() == R.Values.Num() &&
                Started.Clamped.Num() == (bFilter ? 2 : 1) && Started.Applied[0].Value == 24.f &&
                (!bFilter || Started.Applied.Last().Value == 20.f) && S->Inspect(H).bWavePlayer);
            auto Read = [&](FName Key) -> const FAudioParameter*
            {
                return S->GetComponent(H)->GetInstanceParameters().FindByPredicate([Key](const auto& P) { return P.ParamName == Key; });
            };
            TestTrue(TEXT("Loop sent to this component"), Read(TEXT("Loop")) && Read(TEXT("Loop"))->BoolParam);
            TestTrue(TEXT("No late seek"), S->Update(H, {{TEXT("StartSeconds"), .1f}}).Code == TEXT("StartupOnly"));
            TestTrue(TEXT("Reject whole batch if loop duration invalid"),
                S->Update(H, {{TEXT("PitchSemitones"), 2.f}, {TEXT("LoopDurationSeconds"), 0.f}}).Code == TEXT("InputOutOfRange") &&
                Read(TEXT("PitchSemitones")) && Read(TEXT("PitchSemitones"))->FloatParam == 24.f);
            TestTrue(TEXT("Reject loop start beyond the recording"), S->Update(H, {{TEXT("LoopStartSeconds"), 1.e10f}}).Code == TEXT("InputOutOfRange"));
            const auto Tiny = S->Update(H, {{TEXT("LoopDurationSeconds"), 1.e-12f}});
            TestTrue(TEXT("Sub-frame loop is bounded before entering the audio thread"), Tiny.bAccepted &&
                Tiny.Clamped.Num() == 1 && Tiny.Applied.Num() == 1 && Tiny.Applied[0].Value > Tiny.Clamped[0].Value);
            TestTrue(TEXT("Update loop range and pitch"), S->Update(H, {{TEXT("LoopDurationSeconds"), .1f},
                {TEXT("LoopStartSeconds"), 0.f}, {TEXT("PitchSemitones"), -3.f}}).bAccepted);
            TestTrue(TEXT("Restore page defaults"), S->Update(H, {}, NAME_None, {TEXT("PitchSemitones"), TEXT("LoopDurationSeconds")}).bAccepted &&
                Read(TEXT("PitchSemitones")) && Read(TEXT("PitchSemitones"))->FloatParam == 0.f &&
                Read(TEXT("LoopDurationSeconds")) && Read(TEXT("LoopDurationSeconds"))->FloatParam == -1.f);
            TestTrue(TEXT("Cutoff only on the filtered version"), S->Update(H, {{TEXT("LowpassHz"), 1200.f}}).bAccepted == bFilter);
            S->Stop(H);
            R.Values = {{TEXT("StartSeconds"), 0.f}, {TEXT("PitchSemitones"), 0.f}};
            const auto Once = S->PlayOneShot(R);
            TestTrue(TEXT("Independent finite playback on the same player"), Once.bAccepted &&
                S->GetComponent(Once.Handle)->GetInstanceParameters().ContainsByPredicate([](const auto& P)
                { return P.ParamName == TEXT("Loop") && !P.BoolParam; }));
            S->Stop(Once.Handle);
            AddInfo(FString::Printf(TEXT("DSFX_RUNTIME_WAVE player=%s filtered=%d"), **Path, bFilter));
        }
        return !HasAnyErrors();
    }
}
#endif
