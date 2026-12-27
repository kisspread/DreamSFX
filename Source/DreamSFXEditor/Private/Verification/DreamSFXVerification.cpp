#include "DreamSFXVerification.h"
#include "DreamSFXVerificationPrivate.h"

#include "Agent/DreamSFXAgent.h"
#include "Audio.h"
#include "DreamSFXGraphInstance.h"
#include "DreamSFXGraphPreview.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "IAudioParameterTransmitter.h"
#include "MetasoundGenerator.h"
#include "MetasoundSource.h"
#include "Misc/FileHelper.h"
#include "Misc/ScopeExit.h"
#include "Sound/SoundGenerator.h"
#include "UObject/StrongObjectPtr.h"

namespace DreamSFX::Agent::Verification
{
    namespace Render
    {
        struct FPass
        {
            FRenderProgress* Progress;
            int32 Begin, End;

            bool Advance(int32 Percent, FObject Result, FString& Error) const
            {
                if (!Progress) return true;
                if (Progress->bCancel.Load())
                    return Fail(Result, TEXT("DSFX244"), Error, TEXT("Offline Core rendering cancelled"));
                const int32 Next = Begin + (End - Begin) * Percent / 100;
                if (Next > Progress->Percent.Load()) Progress->Percent.Store(Next);
                return true;
            }
        };

        struct FBlockTimes
        {
            double SetupMs = 0., FirstUs = 0.;
            int32 Count = 0;
            TArray<double> Steady;

            void Add(double Microseconds, bool bFull)
            {
                if (Count++ == 0) FirstUs = Microseconds;
                else if (bFull) Steady.Add(Microseconds);
            }

            FObject Summarize(int32 Rate, int32 Block)
            {
                Steady.Sort();
                const int32 N = Steady.Num();
                double Sum = 0.;
                for (double V : Steady) Sum += V;
                const double Mean = N ? Sum / N : 0.;
                FObject Timing = MakeShared<FJsonObject>();
                Timing->SetNumberField(TEXT("setupMs"), SetupMs);
                Timing->SetNumberField(TEXT("blockFrames"), Block);
                Timing->SetNumberField(TEXT("blocks"), Count);
                Timing->SetNumberField(TEXT("firstBlockUs"), FirstUs);
                Timing->SetNumberField(TEXT("steadyBlocks"), N);
                Timing->SetNumberField(TEXT("meanUs"), Mean);
                Timing->SetNumberField(TEXT("p50Us"), N ? Steady[(N - 1) / 2] : 0.);
                Timing->SetNumberField(TEXT("p95Us"), N ? Steady[(95 * N - 1) / 100] : 0.);
                Timing->SetNumberField(TEXT("maxUs"), N ? Steady.Last() : 0.);
                Timing->SetNumberField(TEXT("realtimeRatio"), Mean * Rate / (1.e6 * Block));
                return Timing;
            }
        };

        static TArray<FAudioParameter> Parameters(const V2::FGraphIR& Graph, const FStep& Change)
        {
            TArray<FAudioParameter> Params;
            if (!Change.State.IsNone()) Params.Emplace(TEXT("State"), Change.State.ToString());
            for (const auto& Pair : Change.Values)
            {
                const auto& Input = Graph.Inputs[Pair.Key];
                Params.Emplace(Input.Name, Pair.Value.Get(Input.MetaSoundDefault()));
            }
            return Params;
        }

        struct FNative
        {
            TStrongObjectPtr<UMetaSoundSource> Source;
            TSharedPtr<Audio::IParameterTransmitter> Transmitter;
            ISoundGeneratorPtr Generator;
            TArray<float> Samples;
            FBlockTimes Times;
            double LastUs = 0.;
            int32 WaitingBlocks = 0;

            ~FNative()
            {
                if (Generator)
                {
                    Generator->OnEndGenerate();
                    Source->OnEndGenerate(Generator);
                }
                if (Transmitter) Transmitter->OnDeleteActiveSound();
            }

            void Read()
            {
                const double Start = FPlatformTime::Seconds();
                Generator->GetNextBuffer(Samples.GetData(), Samples.Num(), true);
                LastUs = (FPlatformTime::Seconds() - Start) * 1.e6;
            }

            bool Open(UMetaSoundSource* InSource, int32 Rate, TArray<FAudioParameter>&& Inputs, bool bUseUpdates, FString& Error)
            {
                if (!IsInGameThread()) { Error = TEXT("Native MetaSound capture requires the game thread"); return false; }
                const double Start = FPlatformTime::Seconds();
                if (!IsValid(InSource)) { Error = TEXT("Expected a valid MetaSound source"); return false; }
                Source.Reset(InSource);
                Source->InitResources();

                // Parameter router entries outlive the weak channels. Limit this
                // game-thread-only renderer to a small high-numbered ID range.
                static uint32 Sequence = 0;
                FSoundGeneratorInitParams Init;
                Init.InstanceID = Init.AudioComponentId = 0x4453465856524600ULL + ((++Sequence) & 63);
                Init.AudioDeviceID = 0;
                Init.NumChannels = 2;
                Init.SampleRate = Rate;
                Init.AudioMixerNumOutputFrames = Init.NumFramesPerCallback = 256;
                Init.GraphName = Source->GetName();
                if (bUseUpdates)
                {
                    Audio::FParameterTransmitterInitParams Tx;
                    Tx.InstanceID = Init.InstanceID;
                    Tx.AudioDeviceID = Init.AudioDeviceID;
                    Tx.SampleRate = Init.SampleRate;
                    Transmitter = Source->CreateParameterTransmitter(MoveTemp(Tx));
                    if (!Transmitter) { Error = TEXT("Cannot create MetaSound input transmitter"); return false; }
                }
                Generator = Source->CreateSoundGenerator(Init, MoveTemp(Inputs));
                if (!Generator) { Error = TEXT("Cannot create native MetaSound generator"); return false; }
                Generator->OnBeginGenerate();
                const auto Native = Source->GetGeneratorForInstanceID(Init.InstanceID).Pin();
                if (!Native || Native->OperatorSettings.GetSampleRate() != Init.SampleRate)
                {
                    Error = TEXT("MetaSound quality settings did not resolve to the requested sample rate");
                    return false;
                }
                const int32 Count = Generator->GetDesiredNumSamplesToRenderPerCallback();
                if (Count < 2 || Count > 2 * MaxRate || Count % 2 || Generator->GetNumChannels() != 2)
                {
                    Error = TEXT("Invalid native stereo block size");
                    return false;
                }
                Samples.SetNumUninitialized(Count);

                // Keep the editor's async builder settings untouched. SetGraph runs
                // when GetNextBuffer installs a pending graph. Discard only waits,
                // never treat silence in a successfully built graph as startup time.
                bool bInstalled = false;
                const auto Handle = Native->AddGraphSetCallback(Metasound::FOnSetGraph::FDelegate::CreateLambda(
                    [&bInstalled]() { bInstalled = true; }));
                ON_SCOPE_EXIT { Native->RemoveGraphSetCallback(Handle); };
                const double Deadline = FPlatformTime::Seconds() + 5.;
                do
                {
                    Read();
                    if (bInstalled)
                    {
                        Times.SetupMs = FMath::Max(0., (FPlatformTime::Seconds() - Start) * 1000. - LastUs / 1000.);
                        return true;
                    }
                    ++WaitingBlocks;
                    FPlatformProcess::SleepNoStats(.001f);
                } while (!Generator->IsFinished() && FPlatformTime::Seconds() < Deadline);
                Error = TEXT("MetaSound graph did not become ready within five seconds");
                return false;
            }
        };

        struct FParity
        {
            int32 First = INDEX_NONE, Different = 0;
            bool bBitIdentical = true;
            double Maximum = 0., Squared = 0.;

            bool Feed(const float* Direct, const float* Native, int32 At, int32 Frames)
            {
                const int32 N = Frames * 2;
                for (int32 I = 0; I < N; ++I)
                {
                    if (!FMath::IsFinite(Direct[I]) || !FMath::IsFinite(Native[I])) return false;
                    const double Delta = double(Direct[I]) - Native[I];
                    if (FMath::AsUInt(Direct[I]) != FMath::AsUInt(Native[I]))
                    {
                        bBitIdentical = false;
                        if (First == INDEX_NONE) First = At + I / 2;
                        ++Different;
                    }
                    Maximum = FMath::Max(Maximum, FMath::Abs(Delta));
                    Squared += Delta * Delta;
                }
                return true;
            }

            FObject Report(int32 Frames) const
            {
                FObject Row = MakeShared<FJsonObject>();
                Row->SetNumberField(TEXT("matchedFrames"), Frames);
                Row->SetNumberField(TEXT("firstMismatchFrame"), First);
                Row->SetNumberField(TEXT("differentSamples"), Different);
                Row->SetNumberField(TEXT("maxAbsDelta"), Maximum);
                Row->SetNumberField(TEXT("rmsDelta"), Frames > 0 ? FMath::Sqrt(Squared / (2. * Frames)) : 0.);
                Row->SetBoolField(TEXT("bitIdentical"), bBitIdentical);
                return Row;
            }
        };

        static bool Apply(const V2::FGraphIR& Graph, const FStep& Step, V2::FGraphInstance& Core)
        {
            if (!Step.State.IsNone() && !Core.SetState(Step.State)) return false;
            for (const auto& Pair : Step.Values)
            {
                const auto& Input = Graph.Inputs[Pair.Key];
                // Match Graph Player including the special default that lets the
                // audition expression run when its override is cleared.
                if (!Pair.Value.IsSet() || FMath::AsUInt(*Pair.Value) == FMath::AsUInt(Input.MetaSoundDefault()))
                    Core.ClearInput(Input.Name);
                else if (!Core.SetInput(Input.Name, *Pair.Value)) return false;
            }
            return true;
        }

        struct FTrace
        {
            FArray Rows;
            int32 Superseded = 0;
            int64 StateRead = INDEX_NONE;
            TMap<int32, int64> NextRead;

            bool Record(const V2::FGraphIR& Graph, const FStep& Step, int32 Frame, int64 Control)
            {
                FObject Row = MakeShared<FJsonObject>();
                Row->SetNumberField(TEXT("ms"), Step.Ms);
                Row->SetNumberField(TEXT("submittedFrame"), Frame);
                if (Step.bStop) Row->SetBoolField(TEXT("stop"), true);
                else Row->SetNumberField(TEXT("nextControlFrame"), Control);
                if (!Step.State.IsNone())
                {
                    if (StateRead == Control) return false;
                    StateRead = Control;
                    Row->SetStringField(TEXT("state"), Step.State.ToString());
                }
                FObject Values = MakeShared<FJsonObject>();
                FArray Cleared, Replaced;
                for (const auto& Pair : Step.Values)
                {
                    const FString Name = Graph.Inputs[Pair.Key].Name.ToString();
                    if (Pair.Value.IsSet()) Values->SetNumberField(Name, *Pair.Value);
                    else Cleared.Add(MakeShared<FJsonValueString>(Name));
                    if (const auto* Prior = NextRead.Find(Pair.Key); Prior && *Prior == Control)
                    {
                        Replaced.Add(MakeShared<FJsonValueString>(Name));
                        ++Superseded;
                    }
                    NextRead.Add(Pair.Key, Control);
                }
                if (!Values->Values.IsEmpty()) Row->SetObjectField(TEXT("values"), Values);
                if (!Cleared.IsEmpty()) Row->SetArrayField(TEXT("clear"), MoveTemp(Cleared));
                if (!Replaced.IsEmpty()) Row->SetArrayField(TEXT("supersedesBeforeTick"), MoveTemp(Replaced));
                Rows.Add(MakeShared<FJsonValueObject>(Row));
                return true;
            }
        };

        static bool Capture(const V2::FGraphPtr& Graph, const FScenario& Plan, FObject Result, TArray<float>& Stereo,
            FString& Error, const FPass& Pass)
        {
            if (!Pass.Advance(0, Result, Error)) return false;
            const bool bNative = Plan.Backend != TEXT("core");
            Result->SetStringField(TEXT("backend"), Plan.Backend);
            Result->SetStringField(TEXT("mode"), Plan.bLive ? TEXT("live") : TEXT("oneshot"));
            Result->SetNumberField(TEXT("controlHz"), V2::FGraphInstance::GetControlRate(Graph));
            Result->SetNumberField(TEXT("quantumFrames"), V2::FGraphInstance::GetQuantumFrames());
            Result->SetNumberField(TEXT("seed"), Graph->Seed);

            // The direct render also tells us the exact natural length of a native
            // render. UE pads its last block and can report finished one block later.
            const double Begin = FPlatformTime::Seconds();
            V2::FGraphInstance Core;
            FBlockTimes CoreTimes;
            if (!Core.Prepare(Graph, Plan.Rate, Error))
                return Fail(Result, TEXT("DSFX230"), Error, Error);
            if (!Pass.Advance(2, Result, Error)) return false;
            if (!Apply(*Graph, Plan.Initial, Core))
                return Fail(Result, TEXT("DSFX231"), Error, TEXT("Failed to apply initial controls"));
            CoreTimes.SetupMs = (FPlatformTime::Seconds() - Begin) * 1000.;
            FNative Native;
            if (bNative)
            {
                if (!IsInGameThread()) return Fail(Result, TEXT("DSFX241"), Error, TEXT("MetaSound capture requires the game thread"));
                const double Start = FPlatformTime::Seconds();
                auto* Source = V2::BuildGraphPreview(Graph, Error);
                Result->SetNumberField(TEXT("graphBuildMs"), (FPlatformTime::Seconds() - Start) * 1000.);
                if (!Source || !Native.Open(Source, Plan.Rate, Parameters(*Graph, Plan.Initial), !Plan.Changes.IsEmpty(), Error))
                    return Fail(Result, TEXT("DSFX241"), Error, Error);
            }
            const int32 BlockFrames = bNative ? Native.Samples.Num() / 2 : V2::FGraphInstance::GetQuantumFrames();
            const bool bStop = !Plan.Changes.IsEmpty() && Plan.Changes.Last().bStop;
            const int32 LastUpdate = Plan.Changes.Num() - int32(bStop);
            const int32 Limit = bStop ? Plan.Changes.Last().Frame : Plan.FrameLimit;
            int32 StepIndex = 0;
            FTrace Trace;
            Trace.Record(*Graph, Plan.Initial, 0, Core.GetNextControlFrame());
            ON_SCOPE_EXIT
            {
                Result->SetArrayField(TEXT("trace"), MoveTemp(Trace.Rows));
                Result->SetNumberField(TEXT("supersededInputs"), Trace.Superseded);
            };
            FParity Parity;
            TArray<float> Direct;
            Direct.SetNumUninitialized(BlockFrames * 2);
            Stereo.Reserve(2 * Plan.FrameLimit);
            for (int32 At = 0; At < Limit && !Core.IsFinished(); At += BlockFrames)
            {
                if (Pass.Progress && !Pass.Advance(2 + 90 * At / Limit, Result, Error)) return false;
                while (StepIndex < LastUpdate && Plan.Changes[StepIndex].Frame <= At)
                {
                    const FStep& Change = Plan.Changes[StepIndex++];
                    const int64 ReadAt = Core.GetNextControlFrame();
                    if (ReadAt == INDEX_NONE || ReadAt >= Limit)
                        return Fail(Result, TEXT("DSFX240"), Error,
                            FString::Printf(TEXT("Change at %g ms has no remaining control tick before the end"), Change.Ms));
                    if (!Trace.Record(*Graph, Change, At, ReadAt))
                        return Fail(Result, TEXT("DSFX240"), Error,
                            FString::Printf(TEXT("State at %g ms collides with another state before the next control tick"), Change.Ms));
                    if (!Apply(*Graph, Change, Core))
                        return Fail(Result, TEXT("DSFX231"), Error, TEXT("Control update failed"));
                    if (bNative && !Native.Transmitter->SetParameters(Parameters(*Graph, Change)))
                        return Fail(Result, TEXT("DSFX241"), Error, TEXT("Native parameter transmitter rejected the update"));
                }
                const int32 Pull = FMath::Min(BlockFrames, Limit - At);
                const double Start = FPlatformTime::Seconds();
                const int32 Used = Core.Render(Direct.GetData(), Pull);
                CoreTimes.Add((FPlatformTime::Seconds() - Start) * 1.e6, Used == BlockFrames);
                if (Core.GetFirstNonFiniteFrame() != INDEX_NONE)
                {
                    Result->SetNumberField(TEXT("nonFiniteFrame"), Core.GetFirstNonFiniteFrame());
                    return Fail(Result, TEXT("DSFX231"), Error, FString::Printf(
                        TEXT("Non-finite graph output at frame %lld, sanitized during playback"), Core.GetFirstNonFiniteFrame()));
                }
                if (Core.HasRenderError() || (Used != Pull && !Core.IsFinished()))
                    return Fail(Result, TEXT("DSFX231"), Error, FString::Printf(TEXT("Render fault in block starting at frame %d"), At));
                if (bNative)
                {
                    if (At > 0)
                    {
                        if (Native.Generator->IsFinished())
                            return Fail(Result, TEXT("DSFX242"), Error, TEXT("Native generator finished before the direct signal"));
                        Native.Read();
                    }
                    Native.Times.Add(Native.LastUs, Used == BlockFrames);
                    if (!Parity.Feed(Direct.GetData(), Native.Samples.GetData(), At, Used))
                        return Fail(Result, TEXT("DSFX231"), Error, TEXT("Non-finite stereo output"));
                    if (Core.IsFinished())
                        for (int32 I = Used * 2; I < Native.Samples.Num(); ++I)
                            if (Native.Samples[I] != 0.f)
                                return Fail(Result, TEXT("DSFX242"), Error, TEXT("Nonzero native output beyond the natural end"));
                    Stereo.Append(Native.Samples.GetData(), Used * 2);
                }
                else Stereo.Append(Direct.GetData(), Used * 2);
            }

            const int32 Captured = Stereo.Num() / 2;
            if (StepIndex < LastUpdate || (bStop && Captured < Limit))
                return Fail(Result, TEXT("DSFX240"), Error, FString::Printf(
                    TEXT("Change at %g ms is unreachable before completion or block quantization"), Plan.Changes[StepIndex].Ms));
            if (!Plan.bExplicitDuration && !Core.IsFinished() && !bStop)
                return Fail(Result, TEXT("DSFX231"), Error, TEXT("Signal did not end within the declared preview and tail"));
            if (Plan.bLive && Core.IsFinished())
                return Fail(Result, TEXT("DSFX231"), Error, TEXT("Live input control ended unexpectedly"));

            FObject Timing = MakeShared<FJsonObject>();
            Timing->SetObjectField(TEXT("core"), CoreTimes.Summarize(Plan.Rate, BlockFrames));
            if (bNative)
            {
                if (Core.IsFinished())
                {
                    for (int32 Pad = 0; !Native.Generator->IsFinished() && Pad < 4; ++Pad)
                    {
                        Native.Read();
                        for (float Sample : Native.Samples)
                            if (Sample != 0.f)
                                return Fail(Result, TEXT("DSFX242"), Error, TEXT("Nonzero native transport padding"));
                    }
                    if (!Native.Generator->IsFinished())
                        return Fail(Result, TEXT("DSFX242"), Error, TEXT("Native generator did not report completion"));
                }
                Timing->SetObjectField(TEXT("metasound"), Native.Times.Summarize(Plan.Rate, BlockFrames));
                Timing->SetNumberField(TEXT("asyncWaitBlocks"), Native.WaitingBlocks);
                Result->SetObjectField(TEXT("metaComparison"), Parity.Report(Captured));
                Result->SetBoolField(TEXT("generatorFinished"), Native.Generator->IsFinished());
            }
            Result->SetObjectField(TEXT("performance"), Timing);

            if (bStop) Trace.Record(*Graph, Plan.Changes.Last(), Limit, INDEX_NONE);
            Result->SetNumberField(TEXT("renderedFrames"), Captured);
            Result->SetBoolField(TEXT("naturallyFinished"), Core.IsFinished());
            Result->SetStringField(TEXT("endReason"), Core.IsFinished() ? TEXT("natural") : (bStop ? TEXT("stop") : TEXT("duration")));
            Result->SetBoolField(TEXT("truncated"), !Plan.bLive && !Core.IsFinished());
            if (Plan.bExplicitDuration && Captured < Plan.FrameLimit)
                Stereo.AddZeroed((Plan.FrameLimit - Captured) * 2);
            FObject Counts = MakeShared<FJsonObject>();
            for (const auto& Pair : Core.GetVoiceStartCounts()) Counts->SetNumberField(Pair.Key.ToString(), Pair.Value);
            Result->SetObjectField(TEXT("voiceStarts"), Counts);
            if (Plan.Backend == TEXT("both") && !Parity.bBitIdentical)
                return Fail(Result, TEXT("DSFX242"), Error, TEXT("Core and native PCM differ, see metaComparison"));
            return Pass.Advance(92, Result, Error);
        }

        static bool VoiceAssertions(const FScenario& Plan, FObject Result)
        {
            if (Plan.ExpectedStarts.IsEmpty()) return true;
            const auto Counts = Result->GetObjectField(TEXT("voiceStarts"));
            FArray Checks;
            bool bMatched = true;
            for (const auto& Pair : Plan.ExpectedStarts)
            {
                double Starts = -1.;
                Counts->TryGetNumberField(Pair.Key.ToString(), Starts);
                FObject Check = MakeShared<FJsonObject>();
                Check->SetStringField(TEXT("bank"), Pair.Key.ToString());
                Check->SetNumberField(TEXT("expected"), Pair.Value);
                Check->SetNumberField(TEXT("actual"), Starts);
                Check->SetBoolField(TEXT("passed"), Starts == Pair.Value);
                Checks.Add(MakeShared<FJsonValueObject>(Check));
                bMatched &= Starts == Pair.Value;
            }
            Result->SetArrayField(TEXT("voiceAssertions"), MoveTemp(Checks));
            return bMatched;
        }

        static bool SaveWave(TConstArrayView<float> Stereo, int32 Rate, const FString& Directory, const TCHAR* Name,
            const TCHAR* Field, FObject Result, FString& Error)
        {
            if (Directory.IsEmpty()) return true;
            IFileManager& Files = IFileManager::Get();
            const FString Path = Directory / Name;
            if (!Files.MakeDirectory(*Directory, true) || Files.FileExists(*Path))
                return Fail(Result, TEXT("DSFX234"), Error, TEXT("Use a fresh, writable output directory"));
            TArray<int16> Quantized;
            Quantized.Reserve(Stereo.Num());
            for (float V : Stereo)
            {
                if (!FMath::IsFinite(V)) return Fail(Result, TEXT("DSFX231"), Error, TEXT("Non-finite WAV sample"));
                const float S = FMath::Clamp(V, -1.f, 1.f);
                Quantized.Add(int16(FMath::RoundToInt(S * (S < 0.f ? 32768.f : 32767.f))));
            }
            TArray<uint8> Wave;
            SerializeWaveFile(Wave, reinterpret_cast<const uint8*>(Quantized.GetData()), Quantized.Num() * sizeof(int16), 2, Rate);
            if (!FFileHelper::SaveArrayToFile(Wave, *Path, &Files, FILEWRITE_NoReplaceExisting))
                return Fail(Result, TEXT("DSFX234"), Error, TEXT("Cannot write audition file"));
            Result->SetStringField(Field, Name);
            return true;
        }
    }
}

namespace DreamSFX::Agent
{
    bool CapturePlayer(UMetaSoundSource* Source, int32 Rate, int32 Frames, TArray<float>& Stereo,
        TSharedRef<FJsonObject> Result, FString& Error, TArray<FAudioParameter> Inputs, bool bCheckEnd)
    {
        using namespace Verification;
        Error.Reset();
        Stereo.Reset();
        if (Rate < MinRate || Rate > MaxRate || Frames < 1 || Frames > Rate * (MaxDurationMs / 1000))
            return Fail(Result, TEXT("DSFX240"), Error, TEXT("Expected 8000-96000 Hz and 1 frame to 150 seconds"));
        Render::FNative Native;
        if (!Native.Open(Source, Rate, MoveTemp(Inputs), false, Error)) return Fail(Result, TEXT("DSFX241"), Error, Error);
        const int32 BlockFrames = Native.Samples.Num() / 2;
        Stereo.Reserve(Frames * 2);
        int32 Pulled = 0;
        for (int32 At = 0; At < Frames; At += BlockFrames)
        {
            if (At > 0) Native.Read();
            // In UE 5.8, finish is deferred by one callback. That callback
            // does not run the graph or carry more signal.
            if (Native.Generator->IsFinished()) break;
            Pulled += BlockFrames;
            const int32 Used = FMath::Min(BlockFrames, Frames - At);
            Native.Times.Add(Native.LastUs, Used == BlockFrames);
            Stereo.Append(Native.Samples.GetData(), Used * 2);
        }
        if (Stereo.IsEmpty()) return Fail(Result, TEXT("DSFX241"), Error, TEXT("Empty MetaSound output"));
        // Flush deferred completion without advancing the graph beyond the measurement.
        Native.Generator->GetNextBuffer(Native.Samples.GetData(), 0, true);
        if (bCheckEnd)
        {
            // A one-sample delay on On Finished can land at frame 0 of the
            // following native block. Inspect that boundary without counting
            // the probe in the signal, block counts or performance statistics.
            int32 ProbeFrames = 0;
            const int32 Overshoot = Pulled - Stereo.Num() / 2;
            double TailPeak = 0.;
            auto InspectTail = [&](int32 Count)
            {
                for (int32 I = 2 * (BlockFrames - Count); I < Native.Samples.Num(); ++I)
                {
                    if (!FMath::IsFinite(Native.Samples[I])) return false;
                    TailPeak = FMath::Max(TailPeak, FMath::Abs(double(Native.Samples[I])));
                }
                return true;
            };
            if (!InspectTail(Overshoot)) return Fail(Result, TEXT("DSFX231"), Error, TEXT("Non-finite native block tail"));
            Result->SetBoolField(TEXT("finishedAtLimit"), Native.Generator->IsFinished());
            if (!Native.Generator->IsFinished())
            {
                Native.Read();
                ProbeFrames = BlockFrames;
                if (!InspectTail(ProbeFrames)) return Fail(Result, TEXT("DSFX231"), Error, TEXT("Non-finite completion probe"));
                Native.Generator->GetNextBuffer(Native.Samples.GetData(), 0, true);
            }
            Result->SetNumberField(TEXT("probeFrames"), ProbeFrames);
            Result->SetNumberField(TEXT("postRollFrames"), Overshoot + ProbeFrames);
            Result->SetNumberField(TEXT("postRollPeak"), TailPeak);
        }
        Result->SetObjectField(TEXT("performance"), Native.Times.Summarize(Rate, BlockFrames));
        Result->SetBoolField(TEXT("generatorFinished"), Native.Generator->IsFinished());
        Result->SetNumberField(TEXT("waitingBlocks"), Native.WaitingBlocks);
        Result->SetNumberField(TEXT("transportFrames"), Pulled);
        Result->SetNumberField(TEXT("requestedFrames"), Frames);
        Result->SetNumberField(TEXT("frames"), Stereo.Num() / 2);
        Result->SetNumberField(TEXT("sampleRate"), Rate);
        Result->SetBoolField(TEXT("ok"), true);
        return true;
    }

    bool Verify(const V2::FGraphPtr& Graph, const TSharedRef<FJsonObject>& Request, const FString& OutputDir,
        TSharedRef<FJsonObject> Result, FString& Error, TArray<float>* OutStereo, FRenderProgress* Progress)
    {
        using namespace Verification;
        Error.Reset();
        if (OutStereo) OutStereo->Reset();
        FScenario Plan;
        if (!Parse(Graph, *Request, Plan, Error))
            return Fail(Result, TEXT("DSFX240"), Error, Error);
        if (Progress && Plan.Backend != TEXT("core"))
            return Fail(Result, TEXT("DSFX240"), Error, TEXT("Background progress is supported only for backend core"));
        const bool bCompare = !Plan.Compare.Values.IsEmpty();
        const Render::FPass A{Progress, 0, bCompare ? 50 : 100};
        const Render::FPass B{Progress, 50, 100};
        TArray<float> Primary, Secondary;
        if (!Render::Capture(Graph, Plan, Result, Primary, Error, A)) return false;
        bool bPassed = Analyze(Primary, Plan, Result, Error);
        if (!Render::VoiceAssertions(Plan, Result) && bPassed)
            bPassed = Fail(Result, TEXT("DSFX243"), Error, TEXT("Unexpected voice bank starts, see voiceAssertions"));
        if (!A.Advance(96, Result, Error)) return false;
        if (bPassed && bCompare)
        {
            for (const auto& Pair : Plan.Compare.Values) Plan.Initial.Values.Add(Pair.Key, Pair.Value);
            Plan.Checks.Reset();
            Plan.ExpectedStarts.Reset();
            auto Other = MakeShared<FJsonObject>();
            Result->SetObjectField(TEXT("alternate"), Other);
            const bool bCaptured = Render::Capture(Graph, Plan, Other, Secondary, Error, B);
            const bool bAlternateOk = bCaptured && Analyze(Secondary, Plan, Other, Error);
            if (!B.Advance(96, Result, Error)) return false;
            // Keep A/B evidence for a silent or clipping variant. Never compare
            // partially rendered or non-finite buffers.
            if (bCaptured && Other->HasField(TEXT("frames")))
                Result->SetObjectField(TEXT("comparison"), CompareSignals(Primary, Secondary));
            if (!bAlternateOk)
            {
                Result->SetStringField(TEXT("code"), Other->GetStringField(TEXT("code")));
                Result->SetBoolField(TEXT("ok"), false);
                Error = TEXT("compareInputs: ") + Error;
                Result->SetStringField(TEXT("message"), Error);
                bPassed = false;
            }
        }
        // Commit artifacts only after both passes. Cancelled renders leave no partial A-only result.
        // Diagnostic WAVs remain available on failed assertions, never for baking.
        if (!(bCompare ? B : A).Advance(98, Result, Error)) return false;
        if (Progress && !Progress->TryBeginCommit())
            return Fail(Result, TEXT("DSFX244"), Error, TEXT("Offline Core rendering cancelled before commit"));
        if (!Primary.IsEmpty() && !Render::SaveWave(Primary, Plan.Rate, OutputDir, TEXT("audition.wav"), TEXT("wavFile"), Result, Error))
            return false;
        if (Result->HasField(TEXT("comparison")) &&
            !Render::SaveWave(Secondary, Plan.Rate, OutputDir, TEXT("compare.wav"), TEXT("compareWavFile"), Result, Error))
            return false;
        if (!bPassed) return false;
        if (OutStereo) *OutStereo = MoveTemp(Primary);
        if (Progress) Progress->Percent.Store(100);
        return true;
    }
}
