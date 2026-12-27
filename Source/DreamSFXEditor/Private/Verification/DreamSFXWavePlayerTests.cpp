#include "Verification/DreamSFXVerification.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "AudioDecompress.h"
#include "ContentStreaming.h"
#include "Dom/JsonObject.h"
#include "MetasoundFrontendDocument.h"
#include "MetasoundSource.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "Modules/ModuleManager.h"
#include "Sound/SoundWave.h"
#include "UObject/Package.h"

namespace DreamSFX::Agent::VerificationTests
{
    namespace WaveProbe
    {
        struct FRead
        {
            TArray<float> Samples;
            int32 Frames = 0;
            int32 Block = 0;
            bool bFinished = false;
            double Left = 0., Right = 0.;
            int32 Last = INDEX_NONE;
            double CrossingsPerSecond = 0.;
        };

        static bool Pull(FAutomationTestBase& Test, UMetaSoundSource* Source, int32 Rate, int32 Limit,
            const TCHAR* Label, FRead& Out, TArray<FAudioParameter> Params = {})
        {
            FString Error;
            auto Capture = MakeShared<FJsonObject>();
            auto Signal = MakeShared<FJsonObject>();
            if (!CapturePlayer(Source, Rate, Limit, Out.Samples, Capture, Error, MoveTemp(Params)) ||
                !AnalyzeStereo(Out.Samples, Rate, MakeShared<FJsonObject>(), Signal, Error))
            {
                Test.AddError(FString(Label) + TEXT(": ") + Error);
                return false;
            }
            Out.Frames = Out.Samples.Num() / 2;
            Out.Block = int32(Capture->GetObjectField(TEXT("performance"))->GetNumberField(TEXT("blockFrames")));
            Out.bFinished = Capture->GetBoolField(TEXT("generatorFinished"));
            Out.Left = Signal->GetNumberField(TEXT("leftRms"));
            Out.Right = Signal->GetNumberField(TEXT("rightRms"));
            Out.Last = int32(Signal->GetNumberField(TEXT("lastActiveFrame")));
            int32 Crossings = 0;
            for (int32 I = 1; I <= Out.Last; ++I)
                Crossings += Out.Samples[2 * I - 2] <= 0.f && Out.Samples[2 * I] > 0.f;
            Out.CrossingsPerSecond = double(Crossings) * Rate / FMath::Max(1, Out.Last + 1);
            Test.AddInfo(FString::Printf(TEXT("DSFX_WAVE_PLAYER case=%s captured=%d lastActive=%d end=%d rmsL=%.8f rmsR=%.8f crossingsHz=%.2f"),
                Label, Out.Frames, Out.Last, Out.bFinished, Out.Left, Out.Right, Out.CrossingsPerSecond));
            return true;
        }

        static const FMetasoundFrontendLiteral* Default(UMetaSoundSource& Source, FName Key)
        {
            const auto& Document = static_cast<IMetaSoundDocumentInterface&>(Source).GetConstDocument();
            const auto* Input = Document.RootGraph.GetDefaultInterface().Inputs.FindByPredicate(
                [&](const auto& Vertex) { return Vertex.Name == Key; });
            return Input && !Input->GetDefaults().IsEmpty() ? &Input->GetDefaults()[0].Literal : nullptr;
        }

        static USoundWave* CheckDocument(FAutomationTestBase& Test, UMetaSoundSource& Source, const FString& WavePath, bool bFilter)
        {
            const auto* WaveDefault = Default(Source, TEXT("Wave"));
            UObject* Object = nullptr;
            if (!Test.TestTrue(TEXT("Player stores the requested SoundWave as its real Wave default"),
                WaveDefault && WaveDefault->TryGet(Object) && IsValid(Object) && Object->GetPathName() == WavePath))
                return nullptr;
            auto* Wave = Cast<USoundWave>(Object);
            if (!Test.TestTrue(TEXT("Saved default is a SoundWave"), Wave && Wave->GetClass() == USoundWave::StaticClass()))
                return nullptr;
            const auto* Loop = Default(Source, TEXT("Loop"));
            bool bLoop = true;
            Test.TestTrue(TEXT("Loop defaults off"), Loop && Loop->TryGet(bLoop) && !bLoop);
            for (FName Key : {FName(TEXT("StartSeconds")), FName(TEXT("PitchSemitones")), FName(TEXT("LoopStartSeconds")), FName(TEXT("LoopDurationSeconds"))})
            {
                const auto* Field = Default(Source, Key);
                float V;
                Test.TestTrue(Key.ToString() + TEXT(" has the expected saved default"),
                    Field && Field->TryGet(V) && V == (Key == TEXT("LoopDurationSeconds") ? -1.f : 0.f));
            }
            const auto* Cutoff = Default(Source, TEXT("LowpassHz"));
            float Hz;
            Test.TestTrue(TEXT("Low-pass input available only on filter variant"),
                bFilter ? Cutoff && Cutoff->TryGet(Hz) && Hz >= 20.f && Hz <= 20000.f : Cutoff == nullptr);
            return Wave;
        }

        static bool CheckDry(FAutomationTestBase& Test, UMetaSoundSource* Player, int32 Rate, TConstArrayView<float> Reference)
        {
            const int32 Frames = Reference.Num() / 2;
            const int32 Limit = Frames + Rate / 10;
            FRead Dry;
            if (!Pull(Test, Player, Rate, Limit, TEXT("dry"), Dry)) return false;
            if (!Test.TestTrue(TEXT("Dry player ends with no more than a native block of extra padding"),
                Dry.bFinished && Dry.Frames >= Frames && Dry.Frames <= Frames + Dry.Block)) return false;
            float MaxError = 0.f;
            for (int32 I = 0; I < Reference.Num(); ++I)
                MaxError = FMath::Max(MaxError, FMath::Abs(Reference[I] - Dry.Samples[I]));
            Test.TestTrue(TEXT("Saved dry player decodes the imported PCM"), MaxError <= 1.5f / 32768.f);
            Test.AddInfo(FString::Printf(TEXT("DSFX_WAVE_PLAYER sampleCount=%d maxDryDelta=%.9g"), Reference.Num(), MaxError));
            for (int32 I = Reference.Num(); I < Dry.Samples.Num(); ++I)
                if (!Test.TestEqual(TEXT("Only native zero padding follows the dry recording"), Dry.Samples[I], 0.f)) return false;

            // The probe uses the short confirmation sound. These binary-exact
            // times exercise the Time pins and the 50 ms minimum loop region.
            constexpr float Start = .03125f;
            constexpr float Duration = .0625f;
            const int32 Offset = int32(Start * Rate), Period = int32(Duration * Rate);
            if (!Test.TestTrue(TEXT("Use a probe with at least 94 ms of audio"), Frames > Offset + Period)) return false;
            FRead Seek;
            if (!Pull(Test, Player, Rate, Limit, TEXT("seek"), Seek, {FAudioParameter(TEXT("StartSeconds"), Start)})) return false;
            if (!Test.TestTrue(TEXT("StartSeconds shortens playback"), Seek.bFinished && Seek.Frames >= Frames - Offset &&
                Seek.Frames <= Frames - Offset + Seek.Block)) return false;
            float SeekDelta = 0.f;
            for (int32 I = 0; I < 2 * (Frames - Offset); ++I)
                SeekDelta = FMath::Max(SeekDelta, FMath::Abs(Seek.Samples[I] - Dry.Samples[I + 2 * Offset]));
            Test.TestTrue(TEXT("StartSeconds lands on the matching PCM frame"), SeekDelta < 1.e-5f);

            FRead Loop;
            const int32 LoopLimit = 2 * Frames + 7;
            TArray<FAudioParameter> Params;
            Params.Emplace(TEXT("Loop"), true);
            Params.Emplace(TEXT("LoopStartSeconds"), Start);
            Params.Emplace(TEXT("LoopDurationSeconds"), Duration);
            if (!Pull(Test, Player, Rate, LoopLimit, TEXT("region"), Loop, MoveTemp(Params))) return false;
            if (!Test.TestTrue(TEXT("Loop is still rendering at the explicit stop boundary"),
                !Loop.bFinished && Loop.Frames == LoopLimit)) return false;
            float LoopDelta = 0.f;
            for (int32 At = 0; At < LoopLimit; ++At)
            {
                const int32 SourceFrame = At < Offset ? At : Offset + (At - Offset) % Period;
                for (int32 Ch = 0; Ch < 2; ++Ch)
                    LoopDelta = FMath::Max(LoopDelta, FMath::Abs(Loop.Samples[2 * At + Ch] - Dry.Samples[2 * SourceFrame + Ch]));
            }
            Test.TestTrue(TEXT("Loop repeats the requested source region on both channels"), LoopDelta < 1.e-5f);
            Test.AddInfo(FString::Printf(TEXT("DSFX_WAVE_PLAYER seekDelta=%.9g loopDelta=%.9g"), SeekDelta, LoopDelta));

            FRead Shift;
            if (!Pull(Test, Player, Rate, Limit, TEXT("pitch12"), Shift, {FAudioParameter(TEXT("PitchSemitones"), 12.f)})) return false;
            Test.TestTrue(TEXT("A positive octave approximately halves the active duration"),
                Shift.bFinished && Shift.Last > .4 * Dry.Last && Shift.Last < .6 * Dry.Last);
            Test.TestTrue(TEXT("The octave shift approximately doubles the observed zero crossing rate"),
                Shift.CrossingsPerSecond > 1.7 * Dry.CrossingsPerSecond && Shift.CrossingsPerSecond < 2.3 * Dry.CrossingsPerSecond);
            FRead Replay;
            if (!Pull(Test, Player, Rate, Limit, TEXT("restart"), Replay)) return false;
            Test.TestTrue(TEXT("A fresh generator has no residual loop, pitch or seek"), Replay.bFinished && Replay.Samples == Dry.Samples);
            return true;
        }

        static bool CheckFilter(FAutomationTestBase& Test, UMetaSoundSource* Source, int32 Rate, int32 Frames)
        {
            FRead Original, Closed, Open;
            const int32 Limit = Frames + Rate / 10;
            if (!Pull(Test, Source, Rate, Limit, TEXT("filter"), Original) ||
                !Pull(Test, Source, Rate, Limit, TEXT("filter150"), Closed, {FAudioParameter(TEXT("LowpassHz"), 150.f)}) ||
                !Pull(Test, Source, Rate, Limit, TEXT("filter14k"), Open, {FAudioParameter(TEXT("LowpassHz"), 14000.f)}))
                return false;
            Test.TestTrue(TEXT("Both filter branches preserve the completion trigger"),
                Original.bFinished && Closed.bFinished && Open.bFinished && Closed.Frames == Open.Frames);
            Test.TestTrue(TEXT("A 150 Hz filter attenuates both channels of the confirmation tone"),
                Closed.Left < .6 * Open.Left && Closed.Right < .6 * Open.Right);
            return true;
        }
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FVerifyWavePlayer, "DreamSFX.Agent.Verification.WavePlayer",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
    bool FVerifyWavePlayer::RunTest(const FString&)
    {
        using namespace WaveProbe;
        const TCHAR* Cmd = FCommandLine::Get();
        FString WavePath, DryPath, FilterPath;
        FParse::Value(Cmd, TEXT("DreamSFXTestWave="), WavePath);
        FParse::Value(Cmd, TEXT("DreamSFXTestPlayer="), DryPath);
        FParse::Value(Cmd, TEXT("DreamSFXTestFilter="), FilterPath);
        if (FParse::Param(Cmd, TEXT("nosound")) || !FApp::CanEverRenderAudio())
        {
            AddInfo(TEXT("DSFX_WAVE_PLAYER SKIPPED: audio unavailable. Run with -AllowCommandletAudio -muteaudio and no -nosound."));
            return true;
        }
        if (WavePath.IsEmpty() || (DryPath.IsEmpty() && FilterPath.IsEmpty()))
        {
            AddInfo(TEXT("DSFX_WAVE_PLAYER SKIPPED: pass -DreamSFXTestWave= plus -DreamSFXTestPlayer= and/or -DreamSFXTestFilter= full asset paths."));
            return true;
        }
        for (FString* Path : {&WavePath, &DryPath, &FilterPath})
        {
            if (Path->IsEmpty()) continue;
            // Console wrappers can supply the UE long package name. Normalize
            // it before the cold-load check as well as the reference check.
            if (!Path->Contains(TEXT(".")) && FPackageName::IsValidLongPackageName(*Path))
                *Path += TEXT(".") + FPackageName::GetLongPackageAssetName(*Path);
            if (!Path->StartsWith(TEXT("/Game/")) || !FPackageName::IsValidObjectPath(*Path) ||
                !FPackageName::DoesPackageExist(FPackageName::ObjectPathToPackageName(*Path)))
            {
                AddError(TEXT("Expected an existing /Game/ asset path: ") + *Path);
                return false;
            }
        }
        // Load the players before loading the recording: verify their serialized
        // object reference, rather than filling the Wave input from the test.
        const bool bWaveCold = FindObject<USoundWave>(nullptr, *WavePath) == nullptr;
        const bool bDryCold = !DryPath.IsEmpty() && FindObject<UMetaSoundSource>(nullptr, *DryPath) == nullptr;
        const bool bFilterCold = !FilterPath.IsEmpty() && FindObject<UMetaSoundSource>(nullptr, *FilterPath) == nullptr;
        AddInfo(FString::Printf(TEXT("DSFX_WAVE_PLAYER coldWave=%d coldDry=%d coldFilter=%d"), bWaveCold, bDryCold, bFilterCold));
        if (FParse::Param(Cmd, TEXT("DreamSFXRequireCold")))
            TestTrue(TEXT("Requested cold load"), bWaveCold && (DryPath.IsEmpty() || bDryCold) && (FilterPath.IsEmpty() || bFilterCold));

        UMetaSoundSource* Dry = nullptr;
        UMetaSoundSource* Filter = nullptr;
        USoundWave* Wave = nullptr;
        if (!DryPath.IsEmpty())
        {
            Dry = LoadObject<UMetaSoundSource>(nullptr, *DryPath);
            if (!TestNotNull(TEXT("Read saved dry player"), Dry)) return false;
            Wave = CheckDocument(*this, *Dry, WavePath, false);
            if (!Wave) return false;
        }
        else AddInfo(TEXT("DSFX_WAVE_PLAYER SKIPPED dry playback: no -DreamSFXTestPlayer"));
        if (!FilterPath.IsEmpty())
        {
            Filter = LoadObject<UMetaSoundSource>(nullptr, *FilterPath);
            if (!TestNotNull(TEXT("Read saved filter player"), Filter)) return false;
            USoundWave* Referenced = CheckDocument(*this, *Filter, WavePath, true);
            if (!Referenced || !TestTrue(TEXT("Both saved players reference the same asset"), !Wave || Wave == Referenced))
                return false;
            Wave = Referenced;
        }
        else AddInfo(TEXT("DSFX_WAVE_PLAYER SKIPPED filter playback: no -DreamSFXTestFilter"));

        if (!TestTrue(TEXT("Players resolved the recording without any injected Wave parameter"),
            Wave && Wave == FindObject<USoundWave>(nullptr, *WavePath))) return false;
        auto Clean = [&]() { return !Wave->GetPackage()->IsDirty() && (!Dry || !Dry->GetPackage()->IsDirty())
            && (!Filter || !Filter->GetPackage()->IsDirty()); };
        if (!TestTrue(TEXT("Use saved, clean probe assets"), Clean())) return false;
        TArray<uint8> Bytes;
        uint32 Rate = 0;
        uint16 Channels = 0;
        if (!TestTrue(TEXT("Expected a short baked stereo PCM16 confirmation probe"), Wave->Duration > 0.f &&
            Wave->Duration <= 5.f && Wave->GetImportedSoundWaveData(Bytes, Rate, Channels) && Channels == 2 &&
            Rate >= 8000 && Rate <= 96000 && Bytes.Num() > 0 && Bytes.Num() % 4 == 0)) return false;
        Wave->FinishCachePlatformData();
        if (!IAudioInfoFactoryRegistry::Get().Find(Wave->GetRuntimeFormat()))
            FModuleManager::Get().LoadModule(TEXT("AdpcmAudioDecoder"));
        if (!TestNotNull(TEXT("PCM decoder registered"), IAudioInfoFactoryRegistry::Get().Find(Wave->GetRuntimeFormat()))) return false;
        const auto Data = Wave->GetSoundWaveProxy()->GetSoundWaveDataRef();
        TArray<FAudioChunkHandle> Held;
        if (Data->IsStreaming() && Data->ShouldUseStreamCaching())
            for (uint32 Chunk = 1; Chunk < Data->GetNumChunks(); ++Chunk)
            {
                auto& Cache = IStreamingManager::Get().GetAudioStreamingManager();
                // In editor builds the first miss always starts an asynchronous DDC read.
                Cache.RequestChunk(Data, Chunk, [](EAudioChunkLoadResult) {}, ENamedThreads::AnyThread, true);
                auto Handle = Cache.GetLoadedChunk(Data, Chunk, true, true);
                if (!TestTrue(TEXT("All test chunks are resident for offline pulls"), Handle.IsValid())) return false;
                Held.Add(MoveTemp(Handle));
            }
        TArray<float> PCM;
        PCM.Reserve(Bytes.Num() / 2);
        for (int32 I = 0; I < Bytes.Num(); I += 2)
        {
            int16 Sample;
            FMemory::Memcpy(&Sample, Bytes.GetData() + I, sizeof(Sample));
            PCM.Add(float(Sample) / 32768.f);
        }
        if (Dry && !CheckDry(*this, Dry, Rate, PCM)) return false;
        if (Filter && !CheckFilter(*this, Filter, Rate, PCM.Num() / 2)) return false;
        TestTrue(TEXT("No package marked dirty by capture or controls"), Clean());
        return !HasAnyErrors();
    }
}
#endif
