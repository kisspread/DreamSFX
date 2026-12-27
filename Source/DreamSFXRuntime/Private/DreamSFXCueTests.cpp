#include "DreamSFXCue.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Components/AudioComponent.h"
#include "DreamSFXCueInternal.h"
#include "DreamSFXGraphAsset.h"
#include "DreamSFXGraphCompiler.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Sound/SoundWaveProcedural.h"
#include "UObject/StrongObjectPtr.h"

namespace DreamSFX::CueTests
{
    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCueContracts, "DreamSFX.Runtime.CueContracts",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

    bool FCueContracts::RunTest(const FString&)
    {
        const auto Compiled = V2::FGraphCompiler::Compile(TEXT(
            "sound test.cue\npreview .1 s\ninput level range 0 1 default 0\n"
            "bus bed { tone=sine(hz=200) -> amp=gain(level=0) }\n"
            "state idle { tick step }\nrule step { bed.amp:level=target(level,.01) at now }\noutput bed.amp\n"));
        if (!TestTrue(TEXT("Compile graph for cue validation"), Compiled.Graph.IsValid())) return false;
        auto* Source = NewObject<USoundWaveProcedural>();
        NewObject<UDreamSFXGraphAsset>(Source, TEXT("DreamSFXGraph"))->Initialize(Compiled.Graph, false);
        auto* Asset = NewObject<UDreamSFXCue>();
        Asset->Macros = {{TEXT("energy"), .25f}};
        auto& Layer = Asset->Layers.AddDefaulted_GetRef();
        Layer.Name = TEXT("jet");
        Layer.Mode = EDreamSFXPlaybackMode::Live;
        Layer.State = TEXT("idle");
        Layer.Variants.Emplace(Source);
        Layer.Mappings.Add({TEXT("energy"), EDreamSFXCueTarget::Input, TEXT("level"), 1.f, 0.f});
        Layer.Mappings.Add({TEXT("energy"), EDreamSFXCueTarget::Gain, NAME_None, .2f, 1.f});
        Layer.Gain = .5f;
        FString Error;
        if (!Asset->Validate(Error)) { AddError(Error); return false; }
        FDreamSFXPlayRequest Request;
        Cue::Map(Layer, Asset->Macros, Request, true);
        TestTrue(TEXT("Reversed input and gain scale"), Request.Values.Num() == 1 &&
            FMath::IsNearlyEqual(Request.Values[0].Value, .75f) && FMath::IsNearlyEqual(Request.Gain, .2f));
        Layer.Mappings[0].Max = -.1f;
        TestFalse(TEXT("Map cannot escape graph input range"), Asset->Validate(Error));
        Layer.Mappings[0].Max = 0.f;
        Layer.Values = {{TEXT("level"), .1f}};
        TestFalse(TEXT("Do not assign the same input twice"), Asset->Validate(Error));
        Layer.Values.Reset();
        Layer.Mappings[0].Input = TEXT("typo");
        TestFalse(TEXT("Reject missing pin"), Asset->Validate(Error));
        Layer.Mappings[0].Input = TEXT("level");
        Layer.Mappings[0].Macro = TEXT("missing");
        TestFalse(TEXT("Reject unknown macro"), Asset->Validate(Error));
        Layer.Mappings[0].Macro = TEXT("energy");
        Layer.State = TEXT("missing");
        TestFalse(TEXT("Reject unknown graph state"), Asset->Validate(Error));
        Layer.State = TEXT("idle");
        const TArray<FDreamSFXValue> Invalid = {{TEXT("energy"), .7f}, {TEXT("typo"), .15f}};
        TestTrue(TEXT("Bad batches are atomic"), !Cue::SetMacros(Asset->Macros, Invalid, Error) && Asset->Macros[0].Value == .25f);
        const TArray<FDreamSFXValue> BadValue = {{TEXT("energy"), 1.01f}};
        TestFalse(TEXT("Normalized inputs only"), Cue::SetMacros(Asset->Macros, BadValue, Error));
        Layer.Variants.Emplace(NewObject<USoundWaveProcedural>());
        TestFalse(TEXT("Every resident variant must support the contract"), Asset->Validate(Error));
        int32 Seen = 0;
        for (uint32 I = 0; I < 32; ++I)
        {
            const int32 Choice = Cue::ChooseVariant(Layer, 173, I);
            TestEqual(TEXT("Deterministic event sequence"), Cue::ChooseVariant(Layer, 173, I), Choice);
            Seen |= 1 << Choice;
        }
        TestEqual(TEXT("Both variants are reachable"), Seen, 3);
        Layer.Variants.Reset();
        TestFalse(TEXT("No empty variant banks"), Asset->Validate(Error));
        return !HasAnyErrors();
    }

    class FCueDeviceCommand final : public IAutomationLatentCommand
    {
        FAutomationTestBase& Test;
        TStrongObjectPtr<UDreamSFXCue> Asset;
        TStrongObjectPtr<UDreamSFXCueComponent> Emitter;
        UWorld* World = nullptr;
        UDreamSFXPlaybackSubsystem* Service = nullptr;
        FDreamSFXHandle Hit;
        int32 Stage = 0;
        double Deadline = 0.;

        FDreamSFXCueVoice Find(FName Name) const
        {
            for (const auto& V : Emitter->Inspect()) if (V.Layer == Name) return V;
            return {};
        }

        void Tick()
        {
            Service->Tick(0.f);
            static_cast<UActorComponent*>(Emitter.Get())->TickComponent(0.f, LEVELTICK_All, nullptr);
        }

    public:
        FCueDeviceCommand(FAutomationTestBase& InTest, UDreamSFXCue* Cue) : Test(InTest), Asset(Cue) {}
        virtual ~FCueDeviceCommand() override
        {
            if (Emitter.IsValid()) Emitter->DestroyComponent();
            if (World) World->DestroyWorld(false);
        }

        bool Update() override
        {
            if (Stage == 0)
            {
                FString Error;
                if (!Asset->Validate(Error)) { Test.AddError(Error); return true; }
                FWorldInitializationValues Options;
                Options.CreateNavigation(false).CreateAISystem(false).ShouldSimulatePhysics(false).CreateFXSystem(false).SetTransactional(false);
                World = UWorld::CreateWorld(EWorldType::Game, false, NAME_None, nullptr, true, ERHIFeatureLevel::Num, &Options);
                if (!Test.TestNotNull(TEXT("Cue device test requires an audio device"), World->GetAudioDeviceRaw())) return true;
                Service = World->GetSubsystem<UDreamSFXPlaybackSubsystem>();
                if (!Test.TestNotNull(TEXT("Game world playback service"), Service)) return true;
                Emitter.Reset(NewObject<UDreamSFXCueComponent>(World));
                Emitter->bUISound = true; // The editor has no running PIE game clock.
                Emitter->RegisterComponentWithWorld(World);
                Service->PreloadAsset(Asset->Layers[0].Variants[0]);
                Emitter->Preload(Asset.Get());
                Deadline = FPlatformTime::Seconds() + 30.;
                Stage = 1;
                return false;
            }
            if (FPlatformTime::Seconds() > Deadline)
            {
                Test.AddError(FString::Printf(TEXT("Cue device timeout at stage %d"), Stage));
                return true;
            }
            Tick();
            if (Stage == 1)
            {
                if (Emitter->GetPreloadState() == EDreamSFXPreloadState::Loading) return false;
                if (Emitter->GetPreloadState() != EDreamSFXPreloadState::Ready)
                {
                    Test.AddError(Emitter->GetPreloadError());
                    return true;
                }
                const auto Start = Emitter->Start(Asset.Get(), {}, TEXT("stone"), 771, 2);
                if (!Test.TestTrue(TEXT("Live and loop layers start, no automatic one-shot"), Start.bAccepted && Start.Voices == 2))
                {
                    Test.AddError(Start.Code.ToString() + TEXT(" ") + Start.Message);
                    return true;
                }
                const auto Bed = Find(TEXT("bed")).Handle;
                const auto Jet = Find(TEXT("jet")).Handle;
                if (!Test.TestTrue(TEXT("Real Wave Player and graph share the cue"),
                    Bed.IsValid() && Service->Inspect(Bed).bWavePlayer && Service->Inspect(Bed).Mode == EDreamSFXPlaybackMode::Loop &&
                    Jet.IsValid() && Service->Inspect(Jet).Mode == EDreamSFXPlaybackMode::Live)) return true;
                const auto Denied = Emitter->Trigger(TEXT("splash"));
                Test.TestTrue(TEXT("Low-priority splash refused under pressure"), !Denied.bAccepted &&
                    Denied.Code == TEXT("VoiceBudget") && !Find(TEXT("hit")).Handle.IsValid());
                Test.TestTrue(TEXT("Unknown macro leaves current leases intact"),
                    !Emitter->Update({{TEXT("unknown"), .1f}}, NAME_None, 0).bAccepted && Find(TEXT("jet")).Handle == Jet);
                auto Changed = Emitter->Update({{TEXT("energy"), .8f}}, TEXT("stone"), 3);
                const auto JetInfo = Service->Inspect(Jet);
                auto Has = [&](FName Name, float Expected)
                {
                    return JetInfo.Overrides.ContainsByPredicate([&](const auto& V) { return V.Name == Name && FMath::IsNearlyEqual(V.Value, Expected); });
                };
                Test.TestTrue(TEXT("Macro maps to gain and graph without replaying a rejected hit"),
                    Changed.bAccepted && Find(TEXT("bed")).Handle == Bed && Find(TEXT("jet")).Handle == Jet &&
                    Has(TEXT("jet"), .8f) && Has(TEXT("fill"), .3f) && FMath::IsNearlyEqual(Service->Inspect(Bed).Gain, .6f) &&
                    !Find(TEXT("hit")).Handle.IsValid());
                Emitter->Update({}, TEXT("wood"), 3);
                Test.TestTrue(TEXT("Medium drops only the stone layer"), Find(TEXT("bed")).Handle == Bed && Service->Inspect(Jet).bTerminal);
                Emitter->Update({}, TEXT("stone"), 1);
                Test.TestTrue(TEXT("Local budget retains highest priority"), Emitter->Inspect().Num() == 1 && Find(TEXT("bed")).Handle == Bed);
                Emitter->Update({}, TEXT("stone"), 3);
                Service->SetBudgets(1, 3);
                Tick();
                Test.TestTrue(TEXT("Global budget drops the lower priority"), Emitter->Inspect().Num() == 1 && Find(TEXT("bed")).Handle == Bed);
                Service->SetBudgets(3, 3);
                Tick();
                Test.TestTrue(TEXT("Restore on capacity change"), Emitter->Inspect().Num() == 2 &&
                    Find(TEXT("bed")).Handle == Bed && Find(TEXT("jet")).Handle.IsValid() && Find(TEXT("jet")).Handle != Jet);
                if (!Test.TestTrue(TEXT("Trigger explicit one-shot"), Emitter->Trigger(TEXT("splash")).bAccepted)) return true;
                const auto First = Find(TEXT("hit"));
                Emitter->Stop();
                Test.TestTrue(TEXT("Cue stop releases all voices"), Service->GetStats().Active == 0);
                Emitter->Start(Asset.Get(), {{TEXT("energy"), .8f}}, TEXT("stone"), 771, 2);
                Emitter->Trigger(TEXT("splash")); // Replay the refused first event as well.
                Emitter->Update({}, TEXT("stone"), 3);
                Emitter->Trigger(TEXT("splash"));
                const auto Again = Find(TEXT("hit"));
                if (!Test.TestTrue(TEXT("Seed restarts the variation sequence"), First.Handle.IsValid() && Again.Handle.IsValid() &&
                    First.Variant == Again.Variant && First.Handle != Again.Handle)) return true;
                Hit = Again.Handle;
                Emitter->ReleasePreload();
                Test.TestTrue(TEXT("Releasing component preload preserves another owner's pin"),
                    Service->GetStats().Preloads == 1 && Service->GetStats().Active == 3);
                Service->ReleasePreloadedAsset(Asset->Layers[0].Variants[0]);
                Test.AddInfo(FString::Printf(TEXT("DSFX_CUE asset=%s seed=771 variant=%d active=%d"),
                    *Asset->GetPathName(), Again.Variant, Service->GetStats().Active));
                Deadline = FPlatformTime::Seconds() + 35.;
                Stage = 2;
                return false;
            }
            if (!Service->Inspect(Hit).bTerminal) return false;
            Test.TestTrue(TEXT("One-shot ends without retrigger or stopping continuous layers"), Service->Inspect(Hit).Code == TEXT("EngineFinished") &&
                Emitter->Inspect().Num() == 2 && Service->GetStats().Active == 2 && !Find(TEXT("hit")).Handle.IsValid());
            if (Stage == 2)
            {
                const auto OldBed = Find(TEXT("bed")).Handle;
                const auto Jet = Find(TEXT("jet")).Handle;
                Emitter->Update({{TEXT("energy"), 0.f}, {TEXT("side"), .25f}}, TEXT("stone"), 3);
                const auto Muted = Service->Inspect(Jet);
                Test.TestTrue(TEXT("Zero-gain sample releases its slot while the live graph receives zero"),
                    Service->Inspect(OldBed).bTerminal && Muted.bActive && Emitter->Inspect().Num() == 1 &&
                    Muted.Overrides.ContainsByPredicate([](const auto& V) { return V.Name == TEXT("jet") && V.Value == 0.f; }) &&
                    Muted.Overrides.ContainsByPredicate([](const auto& V) { return V.Name == TEXT("side") && V.Value == -.5f; }));
                Emitter->Update({{TEXT("energy"), .8f}}, TEXT("stone"), 3);
                Test.TestTrue(TEXT("Positive gain restores sample without restarting live graph"),
                    Find(TEXT("bed")).Handle != OldBed && Find(TEXT("jet")).Handle == Jet && Service->GetStats().Active == 2);

                // Exercise an alternate priority policy without modifying the saved fixture.
                auto* Alternate = NewObject<UDreamSFXCue>();
                Alternate->Macros = Asset->Macros;
                Alternate->Layers = Asset->Layers;
                auto* Bed = Alternate->Layers.FindByPredicate([](const auto& L) { return L.Name == TEXT("bed"); });
                auto* Splash = Alternate->Layers.FindByPredicate([](const auto& L) { return L.Name == TEXT("hit"); });
                if (!Test.TestTrue(TEXT("Fixture includes the bed and splash"), Bed && Splash)) return true;
                Bed->Values.Add({TEXT("LoopStartSeconds"), 1.e10f});
                FString Error;
                Test.TestFalse(TEXT("Validate wave offsets against the recording"), Alternate->Validate(Error));
                Bed->Values.Pop();
                Bed->Spatial = EDreamSFXSpatialMode::World;
                Splash->Priority = 200;
                if (!Test.TestTrue(TEXT("Alternate spatial cue starts"), Emitter->Start(Alternate, {}, TEXT("stone"), 771, 2).bAccepted)) return true;
                Emitter->SetWorldLocation(FVector(170., 25., 10.));
                Tick();
                const auto PlacedBed = Find(TEXT("bed")).Handle;
                Test.TestTrue(TEXT("World layer follows emitter location"),
                    Service->Inspect(PlacedBed).Location.Equals(Emitter->GetComponentLocation()));
                const auto Outcome = Emitter->Trigger(TEXT("splash"));
                Hit = Find(TEXT("hit")).Handle;
                if (!Test.TestTrue(TEXT("High-priority event displaces only the lower-priority jet"),
                    Outcome.bAccepted && Hit.IsValid() && Find(TEXT("bed")).Handle == PlacedBed && !Find(TEXT("jet")).Handle.IsValid())) return true;
                Deadline = FPlatformTime::Seconds() + 35.;
                Stage = 3;
                return false;
            }
            Test.TestTrue(TEXT("Continuous jet restores after a higher-priority transient"),
                Find(TEXT("jet")).Handle.IsValid() && Find(TEXT("bed")).Handle.IsValid());
            Emitter->DestroyComponent();
            Test.TestTrue(TEXT("Destroying emitter releases all leases"), Service->GetStats().Active == 0 &&
                Service->GetStats().Loading == 0 && Service->GetStats().Preloads == 0);
            return true;
        }
    };

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCueDevice, "DreamSFX.Runtime.CueDevice",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

    bool FCueDevice::RunTest(const FString&)
    {
        FString Path;
        if (!FParse::Value(FCommandLine::Get(), TEXT("DreamSFXTestCue="), Path) || Path.IsEmpty())
        {
            AddInfo(TEXT("CueDevice skipped. Supply -DreamSFXTestCue= with the saved demo.water fixture."));
            return true;
        }
        auto* Asset = LoadObject<UDreamSFXCue>(nullptr, *Path);
        if (!TestNotNull(TEXT("Read saved cue"), Asset)) return false;
        FAutomationTestFramework::Get().EnqueueLatentCommand(MakeShared<FCueDeviceCommand>(*this, Asset));
        return true;
    }
}
#endif
