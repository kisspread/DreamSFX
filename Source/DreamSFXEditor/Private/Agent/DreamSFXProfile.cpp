#include "Agent/DreamSFXWaveAssets.h"
#include "Verification/DreamSFXVerification.h"
#include "Verification/DreamSFXVerificationPrivate.h"
#include "MetasoundSource.h"
#include "AudioDecompress.h"
#include "ContentStreaming.h"
#include "Misc/App.h"
#include "Misc/ConfigCacheIni.h"
#include "Modules/ModuleManager.h"
#include "Sound/SoundWave.h"
#include "UObject/StrongObjectPtr.h"

namespace DreamSFX::Agent
{
    void ProfileWave(const FObject& Args, TConstArrayView<float> Reference, int32 Rate, FAgentReply& Out)
    {
        Out.Data->SetNumberField(TEXT("projectedPcmBytes"), int64(Reference.Num()) * sizeof(int16));
        Out.Data->SetStringField(TEXT("scope"), TEXT("Offline generator callbacks. One voice, excluding asset loading, stream cache misses, mixer effects, spatialization and device I/O."));
        if (!Args->HasField(TEXT("wave")))
        {
            Add(Out.Next, FString(TEXT("For a Wave Player comparison, bake the same inputs and pass the output wavePath as wave.")));
            return;
        }
        if (!FApp::CanEverRenderAudio())
        {
            Out.Fail(TEXT("DSFX321"), TEXT("Native wave playback requires an audio-capable process. Use -AllowCommandletAudio -muteaudio without -nosound, or open an audio-enabled editor."));
            return;
        }
        auto* Wave = ResolveWave(String(Args, TEXT("wave")), Out);
        if (!Wave) return;
        auto Timing = MakeShared<FJsonObject>();
        Out.Data->SetObjectField(TEXT("wavePlayer"), Timing);
        double Start = FPlatformTime::Seconds();
        Wave->FinishCachePlatformData();
        const FName Format = Wave->GetRuntimeFormat();
        Timing->SetStringField(TEXT("codec"), Format.ToString());
        // Commandlets and background hosts often run without an audio device. Load
        // the project's decoder modules before the native Wave Player needs them.
        auto& Registry = IAudioInfoFactoryRegistry::Get();
        if (!Registry.Find(Format))
        {
            TArray<FString> Modules;
            GConfig->GetArray(TEXT("Audio"), TEXT("AudioInfoModules"), Modules, GEngineIni);
            if (Modules.IsEmpty()) Modules = {TEXT("AdpcmAudioDecoder"), TEXT("BinkAudioDecoder"), TEXT("OpusAudioDecoder"), TEXT("VorbisAudioDecoder"), TEXT("RadAudioDecoder")};
            for (const FString& Decoder : Modules)
            {
                FModuleManager::Get().LoadModule(FName(*Decoder));
                if (Registry.Find(Format)) break;
            }
        }
        if (!Registry.Find(Format))
        {
            Out.Fail(TEXT("DSFX320"), TEXT("Missing UE audio decoder for ") + Format.ToString(), TEXT("engine-error"));
            return;
        }
        const auto WaveData = Wave->GetSoundWaveProxy()->GetSoundWaveDataRef();
        // Offline rendering can outpace the audio stream cache by several orders of
        // magnitude. Pin a bounded number of chunks during this measurement only.
        // Streaming cold misses must never masquerade as a fast, silent player.
        TArray<FAudioChunkHandle> Pins;
        int64 PinnedBytes = 0;
        if (WaveData->IsStreaming())
        {
            auto& Cache = IStreamingManager::Get().GetAudioStreamingManager();
            const double Deadline = FPlatformTime::Seconds() + 3.;
            for (uint32 Index = 1; Index < WaveData->GetNumChunks(); ++Index)
            {
                if (PinnedBytes + WaveData->GetSizeOfChunk(Index) > (32 << 20))
                {
                    Out.Fail(TEXT("DSFX322"), TEXT("This measurement would pin over 32 MiB of streaming audio. Compare a shorter bake."));
                    return;
                }
                // In editor builds the first cache miss always starts a DDC load,
                // even when bBlockForLoad is true (AudioStreamingCache.cpp).
                auto Chunk = Cache.GetLoadedChunk(WaveData, Index, false, true);
                while (!Chunk.IsValid() && FPlatformTime::Seconds() < Deadline)
                {
                    FPlatformProcess::SleepNoStats(.001f);
                    Chunk = Cache.GetLoadedChunk(WaveData, Index, false, true);
                }
                if (!Chunk.IsValid())
                {
                    Out.Fail(TEXT("DSFX323"), FString::Printf(TEXT("Stream chunk %u is unavailable. No timing comparison."), Index), TEXT("engine-error"));
                    return;
                }
                PinnedBytes += Chunk.Num();
                Pins.Add(MoveTemp(Chunk));
            }
        }
        Timing->SetNumberField(TEXT("pinnedBytes"), PinnedBytes);
        Timing->SetNumberField(TEXT("pinnedChunks"), Pins.Num());
        Timing->SetNumberField(TEXT("prepareMs"), (FPlatformTime::Seconds() - Start) * 1000.);
        Timing->SetNumberField(TEXT("importedRate"), Wave->GetImportedSampleRate());
        Timing->SetBoolField(TEXT("streaming"), Wave->IsStreaming());
        FString Error;
        Start = FPlatformTime::Seconds();
        TStrongObjectPtr<UMetaSoundSource> Source(MakeWavePlayer(*Wave, GetTransientPackage(), NAME_None, 0.f, Error));
        if (!Source.IsValid()) { Out.Fail(TEXT("DSFX314"), Error, TEXT("engine-error")); return; }
        Timing->SetNumberField(TEXT("graphBuildMs"), (FPlatformTime::Seconds() - Start) * 1000.);
        TArray<float> Stereo;
        if (!CapturePlayer(Source.Get(), Rate, Reference.Num() / 2, Stereo, Timing, Error, {}, true))
        {
            Out.Fail(TEXT("DSFX241"), Error, TEXT("engine-error"));
            return;
        }
        auto Signal = MakeShared<FJsonObject>();
        Timing->SetObjectField(TEXT("signal"), Signal);
        if (!AnalyzeStereo(Stereo, Rate, MakeShared<FJsonObject>(), Signal, Error))
        {
            Out.Fail(String(Signal, TEXT("code"), TEXT("DSFX241")), Error, TEXT("engine-error"));
            return;
        }
        const auto Difference = Verification::CompareSignals(Reference, Stereo);
        Timing->SetObjectField(TEXT("signalDelta"), Difference);
        // A one-sample PCM16 quantization tolerance. Don't recommend a faster path
        // which merely skipped the first chunk or played different content.
        const bool bWindow = Args->HasField(TEXT("durationMs"));
        const bool bComplete = Flag(Timing, TEXT("generatorFinished")) &&
            FMath::Abs(double(Wave->Duration) * Rate - Reference.Num() / 2) < 1. &&
            Number(Timing, TEXT("postRollPeak"), 0.) <= Verification::Pcm16Tolerance;
        Timing->SetStringField(TEXT("comparisonScope"), bWindow ? TEXT("window") : TEXT("whole"));
        const bool bComparable = Reference.Num() == Stereo.Num() && (bWindow || bComplete) &&
            Number(Difference, TEXT("maxAbsDelta"), 1.) <= Verification::Pcm16Tolerance;
        Timing->SetBoolField(TEXT("pcm16Equivalent"), bComparable);
        const auto Performance = Out.Data->GetObjectField(TEXT("render"))->GetObjectField(TEXT("performance"));
        const auto Procedural = Performance->GetObjectField(TEXT("metasound")).ToSharedRef();
        const auto Playback = Timing->GetObjectField(TEXT("performance")).ToSharedRef();
        const double A = Number(Procedural, TEXT("realtimeRatio"), 0.);
        const double B = Number(Playback, TEXT("realtimeRatio"), 0.);
        if (bComparable && A > 0 && B > 0 && Number(Procedural, TEXT("steadyBlocks"), 0) >= 5 && Number(Playback, TEXT("steadyBlocks"), 0) >= 5)
        {
            Timing->SetNumberField(TEXT("proceduralOverWave"), A / B);
            Out.Summary += FString::Printf(TEXT(" Steady per-block procedural / wave cost %.2fx. Excludes setup and device mixing."), A / B);
        }
        else
        {
            Out.Summary += TEXT(" No speed comparison: the audio differs or the sample is too short.");
            Add(Out.Next, FString(TEXT("Match source, inputs, sample rate and duration; inspect signalDelta and warm-up blocks.")));
        }
    }
}
