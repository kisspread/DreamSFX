#include "Agent/DreamSFXAgentInternal.h"
#include "Verification/DreamSFXVerification.h"
#include "ImageUtils.h"
#include "Audio.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace DreamSFX::Agent
{
    // One shared scale for both channels. The cyan upper trace is left, lower amber is right.
    static void SaveEnvelope(TConstArrayView<float> Stereo, const FString& Directory, FAgentReply& Out)
    {
        if (Stereo.Num() < 2) return;
        constexpr int32 W = 1024, H = 232;
        TArray<FColor> Pixels;
        Pixels.Init(FColor(15, 22, 32), W * H);
        float Peak = 0.00001f;
        for (float V : Stereo) Peak = FMath::Max(Peak, FMath::Abs(V));
        const int32 Frames = Stereo.Num() / 2;
        for (int32 X = 0; X < W; ++X)
        {
            if ((X % 128) == 0)
                for (int32 Y = 0; Y < H; ++Y) Pixels[Y * W + X] = FColor(34, 46, 62);
            const int32 Begin = int32(int64(X) * Frames / W);
            const int32 End = FMath::Max(Begin + 1, int32(int64(X + 1) * Frames / W));
            for (int32 C = 0; C < 2; ++C)
            {
                const int32 Mid = C ? H * 3 / 4 : H / 4;
                Pixels[Mid * W + X] = FColor(82, 98, 118);
                float Low = 0.f, High = 0.f;
                for (int32 I = Begin; I < End; ++I)
                {
                    Low = FMath::Min(Low, Stereo[2 * I + C]);
                    High = FMath::Max(High, Stereo[2 * I + C]);
                }
                const FColor Ink = FMath::Max(-Low, High) > 1.f ? FColor(255, 74, 80)
                    : C ? FColor(255, 186, 97) : FColor(91, 224, 209);
                for (int32 Y = Mid - FMath::RoundToInt(High / Peak * 51); Y <= Mid - FMath::RoundToInt(Low / Peak * 51); ++Y)
                    Pixels[Y * W + X] = Ink;
            }
        }
        TArray64<uint8> Compressed;
        FImageUtils::PNGCompressImageArray(W, H, Pixels, Compressed);
        const FString Name = Directory / TEXT("envelope.png");
        if (!Compressed.IsEmpty() && FFileHelper::SaveArrayToFile(Compressed, *Name))
            Out.Artifact(Name, TEXT("image"), FString::Printf(TEXT("Left (cyan) / right (amber), shared peak %.5g"), Peak));
    }

    static bool PrepareBake(const FObject& Args, int32 Rate, const FString& Directory, TArray<float>& Samples, FAgentReply& Out)
    {
        const int32 Trim = int32(FMath::RoundToInt(Number(Args, TEXT("trimStartMs"), 0.) * Rate / 1000.));
        const int32 Blend = int32(FMath::RoundToInt(Number(Args, TEXT("loopCrossfadeMs"), 0.) * Rate / 1000.));
        const int32 Original = Samples.Num() / 2;
        if (!Trim && !Blend) return true;
        if (Trim < 0 || Trim >= Original || Blend < 0 || 2 * Blend >= Original - Trim)
        {
            Out.Fail(TEXT("DSFX327"), TEXT("Keep some audio after trimming. Loop crossfade must be less than half of the remaining length."));
            return false;
        }
        // The last overlap converges on sample Blend-1 of the head. A loop then
        // advances to sample Blend. A complementary raised cosine avoids gain
        // jumps in correlated material without changing the dry audition.
        const int32 Kept = Original - Trim - Blend;
        for (int32 I = 0; I < Blend; ++I)
        {
            const float Weight = .5f - .5f * FMath::Cos(UE_PI * I / FMath::Max(1, Blend - 1));
            for (int32 Channel = 0; Channel < 2; ++Channel)
            {
                float& Tail = Samples[(Original - Blend + I) * 2 + Channel];
                Tail = FMath::Lerp(Tail, Samples[(Trim + I) * 2 + Channel], Weight);
            }
        }
        Samples.RemoveAt(0, (Trim + Blend) * 2, EAllowShrinking::No);
        auto Report = MakeShared<FJsonObject>();
        Out.Data->SetObjectField(TEXT("bakedSignal"), Report);
        Report->SetNumberField(TEXT("trimmedFrames"), Trim);
        Report->SetNumberField(TEXT("overlapFrames"), Blend);
        Report->SetNumberField(TEXT("boundaryStep"), FMath::Max(FMath::Abs(Samples[0] - Samples[2 * Kept - 2]),
            FMath::Abs(Samples[1] - Samples[2 * Kept - 1])));
        FString Error;
        if (!AnalyzeStereo(Samples, Rate, MakeShared<FJsonObject>(), Report, Error))
        {
            Out.Fail(String(Report, TEXT("code"), TEXT("DSFX231")), Error, TEXT("source-error"));
            return false;
        }
        // An exact preview of the trimmed/baked bytes accompanies the raw WAV.
        TArray<int16> PCM;
        PCM.Reserve(Samples.Num());
        for (float V : Samples) PCM.Add(int16(FMath::RoundToInt(V * (V < 0 ? 32768.f : 32767.f))));
        TArray<uint8> Wave;
        SerializeWaveFile(Wave, reinterpret_cast<const uint8*>(PCM.GetData()), PCM.Num() * sizeof(int16), 2, Rate);
        const FString File = Directory / TEXT("baked.wav");
        if (!FFileHelper::SaveArrayToFile(Wave, *File))
        {
            Out.Fail(TEXT("DSFX234"), TEXT("Cannot write the processed preview."), TEXT("engine-error"));
            return false;
        }
        Out.Artifact(File, TEXT("audio"), TEXT("Exact baked PCM after trim and overlap"));
        return true;
    }

    void ProcessAudio(const FString& Action, const FObject& Args, const FDreamSFXSoundDocument& Doc, FAgentReply& Out, FRenderProgress* Progress)
    {
        const bool bBake = Action == TEXT("bake");
        const bool bProfile = Action == TEXT("profile");
        const bool bVerify = Action == TEXT("verify");
        if (!bBake && !bVerify && !bProfile && Action != TEXT("render"))
        {
            Out.Fail(TEXT("DSFX300"), TEXT("Unsupported action."));
            return;
        }
        if (bBake && Args->HasField(TEXT("lowpassHz")) && !Flag(Args, TEXT("player")))
        {
            Out.Fail(TEXT("DSFX300"), TEXT("lowpassHz requires player=true. A SoundWave stores the dry audio."));
            return;
        }
        if (bVerify && !Args->HasField(TEXT("expect")) && !Args->HasField(TEXT("expectStarts")) && !Args->HasField(TEXT("compareInputs")) &&
            String(Args, TEXT("backend")) != TEXT("both"))
        {
            Out.Fail(TEXT("DSFX300"), TEXT("verify needs expectations, compareInputs, or backend=both. Use render for an audition."));
            return;
        }
        const FString Directory = UniqueOutputDirectory();
        if (Directory.IsEmpty()) { Out.Fail(TEXT("DSFX234"), TEXT("Render requires a local Saved directory without links.")); return; }
        auto Request = MakeShared<FJsonObject>();
        for (const auto* Key : {TEXT("mode"),TEXT("backend"),TEXT("sampleRate"),TEXT("durationMs"),TEXT("initialState"),
                                TEXT("inputs"),TEXT("changes"),TEXT("expect"),TEXT("expectStarts"),TEXT("compareInputs"),TEXT("windowMs")})
            if (Args->HasField(Key)) Request->SetField(Key, Args->TryGetField(Key));
        if (bProfile) Request->SetStringField(TEXT("backend"), TEXT("both"));

        // No implicit Live state. A fixed bake freezes exactly one finite authoring pass.
        FString Error;
        TArray<float> Samples;
        auto Measured = MakeShared<FJsonObject>();
        const bool bPassed = Verify(Doc.GetGraph(), Request, Directory, Measured, Error, &Samples, Progress);
        Out.Data->SetObjectField(TEXT("render"), Measured);
        Out.Data->SetStringField(TEXT("id"), Doc.Id());
        Out.Data->SetStringField(TEXT("library"), String(Args, TEXT("library"), TEXT("project")));
        Out.Data->SetStringField(TEXT("sourceRevision"), Doc.Revision());
        Out.Data->SetObjectField(TEXT("request"), Request);
        Out.Data->SetStringField(TEXT("evidence"), TEXT("offline"));
        for (const auto* Key : {TEXT("wavFile"), TEXT("compareWavFile")})
        {
            const FString Base = String(Measured, Key);
            if (!Base.IsEmpty() && Base == FPaths::GetCleanFilename(Base))
                Out.Artifact(Directory / Base, TEXT("audio"), Base);
        }
        if (!bPassed)
        {
            const FString Code = String(Measured, TEXT("code"), TEXT("DSFX231"));
            const bool bSourceError = Code == TEXT("DSFX232") || Code == TEXT("DSFX233") || Code == TEXT("DSFX243") || Code == TEXT("DSFX242");
            Out.Fail(Code, Error.IsEmpty() ? TEXT("Signal verification failed.") : Error,
                bSourceError ? TEXT("source-error") : Code == TEXT("DSFX240") ? TEXT("refused") : TEXT("engine-error"));
            if (Code == TEXT("DSFX232")) Add(Out.Next, FString(TEXT("Check audition expressions, live inputs and state. For intended silence, verify an explicit silent window.")));
        }
        else
        {
            if (Progress && Progress->bCancel.Load()) { Out.Fail(TEXT("cancelled"), TEXT("Cancelled after rendering.")); return; }
            const int32 Rate = int32(Number(Measured, TEXT("sampleRate"), 48000));
            Out.Summary = FString::Printf(TEXT("%s %s: %.3f s at %d Hz, peak %.5g, RMS %.5g, %d clipped samples."),
                bVerify ? TEXT("Verified") : TEXT("Rendered"), *Doc.Id(), Number(Measured, TEXT("durationSeconds"), 0),
                Rate, Number(Measured, TEXT("peak"), 0), Number(Measured, TEXT("rms"), 0), int32(Number(Measured, TEXT("clippedSamples"), 0)));
            SaveEnvelope(Samples, Directory, Out);
            if (bBake)
            {
                if (!PrepareBake(Args, Rate, Directory, Samples, Out)) return;
                if (!Doc.Snapshot()->AreSourcesCurrent(Doc.Id(), Doc.Dependencies(), Error)) Out.Fail(TEXT("DSFX303"), Error);
                else BakeWave(Args, Doc, Samples, Rate, Out);
            }
            if (bProfile) ProfileWave(Args, Samples, Rate, Out);
        }
        // Keep a standalone machine-readable receipt even when a client truncates the text.
        if (!Out.Artifacts.IsEmpty())
        {
            const FString Report = Directory / TEXT("measurements.json");
            if (SaveJson(Out.Data, Report)) Out.Artifact(Report, TEXT("json"), TEXT("Measurements and replay inputs"));
        }
    }
}
