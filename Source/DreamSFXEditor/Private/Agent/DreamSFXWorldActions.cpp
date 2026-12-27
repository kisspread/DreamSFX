#include "Agent/DreamSFXAgentInternal.h"
#include "Verification/DreamSFXVerification.h"
#include "DreamSFXPlaybackSubsystem.h"
#include "Audio.h"
#include "AudioDevice.h"
#include "AudioDeviceHandle.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HAL/FileManager.h"
#include "ISubmixBufferListener.h"
#include "JsonObjectConverter.h"
#include "Misc/FileHelper.h"
#include "Misc/App.h"
#include "HAL/IConsoleManager.h"
#include "Sound/SoundSubmix.h"

namespace DreamSFX::Agent
{
    static UWorld* SelectWorld(const FObject& Args, FAgentReply& Out)
    {
        UWorld* Selected = nullptr;
        const FString Name = String(Args, TEXT("world"));
        FArray Available;
        int32 Matching = 0;
        if (GEngine)
        {
            for (const FWorldContext& Context : GEngine->GetWorldContexts())
            {
                UWorld* Candidate = Context.World();
                if (!IsValid(Candidate) || !Candidate->IsGameWorld() || Candidate->bIsTearingDown || !Candidate->HasBegunPlay()) continue;
                Add(Available, Candidate->GetPathName());
                if (Name.IsEmpty() || Candidate->GetPathName() == Name || Candidate->GetName() == Name)
                {
                    ++Matching;
                    Selected = Candidate;
                }
            }
        }
        Out.Data->SetArrayField(TEXT("availableWorlds"), Available);
        if (Matching != 1)
        {
            Out.Fail(TEXT("DSFX330"), Matching > 1 ? TEXT("More than one game world matched. Pass a full world path.")
                : TEXT("No matching running game world. Start PIE in an audio-enabled editor."));
            return nullptr;
        }
        Out.Data->SetStringField(TEXT("world"), Selected->GetPathName());
        const auto* Bypass = IConsoleManager::Get().FindConsoleVariable(TEXT("au.DisableAppVolume"));
        const bool bBypass = Bypass && Bypass->GetInt() != 0;
        Out.Data->SetNumberField(TEXT("appVolume"), FApp::GetVolumeMultiplier());
        Out.Data->SetBoolField(TEXT("appVolumeBypassed"), bBypass);
        Out.Data->SetBoolField(TEXT("mutedAtOutput"), FApp::IsAudioMuted());
        if (!bBypass && FApp::GetVolumeMultiplier() == 0.f)
            Add(Out.Next, FString(TEXT("Application volume is zero. Check editor focus or run an isolated test with -muteaudio and au.DisableAppVolume 1.")));
        return Selected;
    }

    void InspectWorld(const FObject& Args, FAgentReply& Out)
    {
        UWorld* World = SelectWorld(Args, Out);
        if (!World) return;
        auto* Playback = World->GetSubsystem<UDreamSFXPlaybackSubsystem>();
        if (!Playback) { Out.Fail(TEXT("DSFX331"), TEXT("The selected world has no DreamSFX playback subsystem.")); return; }
        FArray Items, Events;
        for (const auto& Info : Playback->ListPlaybacks(Flag(Args, TEXT("includeFinished"))))
            if (auto Row = FJsonObjectConverter::UStructToJsonObject(Info)) Add(Items, Row.ToSharedRef());
        for (const auto& Event : Playback->GetEventsSince(0))
            if (auto Row = FJsonObjectConverter::UStructToJsonObject(Event)) Add(Events, Row.ToSharedRef());
        const auto Stats = Playback->GetStats();
        Out.Data->SetBoolField(TEXT("hasAudioDevice"), World->GetAudioDevice().IsValid());
        Out.Data->SetObjectField(TEXT("stats"), FJsonObjectConverter::UStructToJsonObject(Stats));
        Out.Data->SetArrayField(TEXT("playbacks"), Items);
        Out.Data->SetArrayField(TEXT("events"), Events);
        Out.Data->SetStringField(TEXT("evidence"), TEXT("componentState"));
        Out.Summary = FString::Printf(TEXT("%d managed components active, %d loading and %d idle. Component state does not establish audibility."),
            Stats.Active, Stats.Loading, Stats.Idle);
    }

    // An independent submix tap never takes ownership of the engine's recording slot.
    // One producer writes into preallocated memory. The game thread reads only the
    // committed prefix. A late audio callback holds its own shared reference.
    class FMixTap final : public ISubmixBufferListener
    {
    public:
        explicit FMixTap(double InSeconds) : Seconds(InSeconds)
        {
            Samples.SetNumUninitialized(2 * FMath::CeilToInt(96000. * Seconds));
        }

        void OnNewSubmixBuffer(const USoundSubmix*, float* Data, int32 Count, int32 Channels, int32 Rate, double) override
        {
            if (bDone.Load()) return;
            if (!Data || Channels < 1 || Rate < 8000 || Rate > 96000 || Count % Channels ||
                (DeviceRate && (Rate != DeviceRate || SourceChannels != Channels)))
            {
                bBadFormat.Store(true);
                bDone.Store(true);
                return;
            }
            if (!DeviceRate) { DeviceRate = Rate; SourceChannels = Channels; }
            const int32 End = FMath::RoundToInt(Seconds * Rate);
            const int32 Start = Frames.Load();
            const int32 ToCopy = FMath::Min(Count / Channels, End - Start);
            for (int32 I = 0; I < ToCopy; ++I)
            {
                Samples[(Start + I) * 2] = Data[I * Channels];
                Samples[(Start + I) * 2 + 1] = Data[I * Channels + (Channels > 1)];
            }
            Frames.Store(Start + ToCopy);
            if (Start + ToCopy >= End) bDone.Store(true);
        }

        bool IsRenderingAudio() const override { return !bDone.Load(); }
        const FString& GetListenerName() const override
        {
            static const FString Name(TEXT("DreamSFX.PIE.Capture"));
            return Name;
        }

        const double Seconds;
        TArray<float> Samples;
        int32 DeviceRate = 0, SourceChannels = 0;
        TAtomic<int32> Frames{0};
        TAtomic<bool> bDone{false}, bBadFormat{false};
    };

    struct FCaptureSession
    {
        TSharedPtr<FMixTap, ESPMode::ThreadSafe> Tap;
        TWeakObjectPtr<UWorld> World;
        FAudioDeviceHandle Device;
        FTSTicker::FDelegateHandle Ticker;
        FDelegateHandle Cleanup;
        double Deadline = 0;

        void Detach()
        {
            Tap->bDone.Store(true);
            if (Device.IsValid())
            {
                Device->UnregisterSubmixBufferListener(Tap.ToSharedRef(), Device->GetMainSubmixObject());
                Device = FAudioDeviceHandle();
            }
        }

        ~FCaptureSession()
        {
            Detach();
            if (Ticker.IsValid()) FTSTicker::GetCoreTicker().RemoveTicker(Ticker);
            FWorldDelegates::OnWorldBeginTearDown.Remove(Cleanup);
        }
    };

    static TUniquePtr<FCaptureSession> Session;

    void Shutdown() { Session.Reset(); }

    void CaptureWorld(const FObject& Args, FAgentReply& Out)
    {
        UWorld* World = SelectWorld(Args, Out);
        if (!World) return;
        const FString Op = String(Args, TEXT("op"));
        if (Session && Session->World != World)
        {
            Out.Fail(TEXT("DSFX332"), TEXT("A different world owns the pending capture."));
            return;
        }
        if (Op == TEXT("start"))
        {
            if (Session)
            {
                Out.Fail(TEXT("DSFX332"), TEXT("A capture already exists. Use stop to retrieve it first."));
                return;
            }
            auto Device = World->GetAudioDevice();
            if (!Device.IsValid() || !World->AllowAudioPlayback())
            {
                Out.Fail(TEXT("DSFX333"), TEXT("Audio playback is disabled. Use an audio-enabled PIE session."));
                return;
            }
            const double Seconds = FMath::Clamp(Number(Args, TEXT("seconds"), 5.), 1., 30.);
            Session = MakeUnique<FCaptureSession>();
            Session->World = World;
            Session->Device = Device;
            Session->Tap = MakeShared<FMixTap, ESPMode::ThreadSafe>(Seconds);
            Session->Deadline = FPlatformTime::Seconds() + Seconds + 3.;
            Session->Cleanup = FWorldDelegates::OnWorldBeginTearDown.AddLambda([](UWorld* Dying)
            {
                if (Session && Session->World == Dying) Session.Reset();
            });
            Session->Ticker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
            {
                if (!Session) return false;
                if (Session->Tap->bDone.Load() || !Session->World.IsValid() || FPlatformTime::Seconds() >= Session->Deadline)
                {
                    Session->Detach();
                    Session->Ticker.Reset();
                    return false;
                }
                return true;
            }), .1f);
            Device->RegisterSubmixBufferListener(Session->Tap.ToSharedRef(), Device->GetMainSubmixObject());
            Out.Summary = TEXT("Recording the UE main submix. Use stop in this world before ending PIE to retrieve the WAV.");
            Out.Data->SetNumberField(TEXT("secondsLimit"), Seconds);
            Out.Data->SetNumberField(TEXT("deviceId"), Device.GetDeviceID());
            return;
        }
        if (Op == TEXT("status"))
        {
            Out.Summary = !Session ? TEXT("No capture.") : Session->Tap->bDone.Load() ? TEXT("Capture ready. Use stop to retrieve.") : TEXT("Recording.");
            Out.Data->SetBoolField(TEXT("recording"), Session && !Session->Tap->bDone.Load());
            Out.Data->SetBoolField(TEXT("pending"), Session.IsValid());
            Out.Data->SetNumberField(TEXT("frames"), Session ? Session->Tap->Frames.Load() : 0);
            return;
        }
        if (!Session || Op != TEXT("stop"))
        {
            Out.Fail(TEXT("DSFX334"), TEXT("Start a capture first."));
            return;
        }
        const auto Tap = Session->Tap;
        Session.Reset();
        const int32 Frames = Tap->Frames.Load();
        if (Frames == 0 || Tap->bBadFormat.Load())
        {
            Out.Fail(TEXT("DSFX335"), TEXT("No stable capture format or samples. Check the audio device and try a longer capture."));
            return;
        }
        const TConstArrayView<float> Samples(Tap->Samples.GetData(), Frames * 2);
        const FString Directory = UniqueOutputDirectory();
        if (Directory.IsEmpty()) { Out.Fail(TEXT("DSFX234"), TEXT("Capture requires a local Saved directory without links.")); return; }
        auto Plan = MakeShared<FJsonObject>();
        for (const auto* Key : {TEXT("windowMs"), TEXT("expect")})
            if (Args->HasField(Key)) Plan->SetField(Key, Args->TryGetField(Key));
        FString Error;
        auto Report = MakeShared<FJsonObject>();
        const bool bValid = AnalyzeStereo(Samples, Tap->DeviceRate, Plan, Report, Error);
        Out.Data->SetObjectField(TEXT("measurement"), Report);
        Out.Data->SetNumberField(TEXT("sourceChannels"), Tap->SourceChannels);
        Out.Data->SetStringField(TEXT("evidence"), TEXT("mainSubmixFrontPair"));
        TArray<int16> PCM;
        PCM.Reserve(Samples.Num());
        for (float V : Samples)
        {
            if (!FMath::IsFinite(V)) { Out.Fail(TEXT("DSFX336"), TEXT("Non-finite sample in mix capture.")); return; }
            PCM.Add(int16(FMath::RoundToInt(FMath::Clamp(V, -1.f, 1.f) * (V < 0 ? 32768.f : 32767.f))));
        }
        TArray<uint8> Wave;
        SerializeWaveFile(Wave, (const uint8*)PCM.GetData(), PCM.Num() * sizeof(int16), 2, Tap->DeviceRate);
        const FString File = Directory / TEXT("main.wav");
        if (!IFileManager::Get().MakeDirectory(*Directory, true) || !FFileHelper::SaveArrayToFile(Wave, *File))
        {
            Out.Fail(TEXT("DSFX234"), TEXT("Cannot save capture WAV."), TEXT("engine-error"));
            return;
        }
        Out.Artifact(File, TEXT("audio"), TEXT("Main submix: front pair (mono duplicated)"));
        if (SaveJson(Out.Data, Directory / TEXT("mix.json"))) Out.Artifact(Directory / TEXT("mix.json"), TEXT("json"), TEXT("Main submix measurements"));
        Out.Summary = FString::Printf(TEXT("Captured %d frames at %d Hz from the main mix. Other voices may be present."), Frames, Tap->DeviceRate);
        if (!bValid) Out.Fail(String(Report, TEXT("code"), TEXT("DSFX243")), Error, TEXT("source-error"));
    }
}
