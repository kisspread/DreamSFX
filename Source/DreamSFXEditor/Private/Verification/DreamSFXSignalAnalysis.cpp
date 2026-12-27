#include "DreamSFXVerificationPrivate.h"

#include <cmath>

namespace DreamSFX::Agent::Verification
{
    namespace Signal
    {
        static double ToDb(double Amplitude)
        {
            return Amplitude > 1.e-9 ? 20. * std::log10(Amplitude) : FloorDb;
        }

        struct FLevels
        {
            double Peak = 0., Rms = 0., LeftRms = 0., RightRms = 0., LeftDC = 0., RightDC = 0.;
            double LeftPeak = 0., RightPeak = 0.;
            int32 Clipped = 0;
            int32 First = INDEX_NONE, Last = INDEX_NONE, QuietFrames = 0, LongestQuiet = 0;
            TOptional<double> Correlation;

            bool IsSilent() const { return Peak <= Silence; }
            double BalanceDb() const { return ToDb(LeftRms) - ToDb(RightRms); }
            double AbsDC() const { return FMath::Max(FMath::Abs(LeftDC), FMath::Abs(RightDC)); }

            void Write(FObject Object, bool bDetails) const
            {
                Object->SetNumberField(TEXT("peak"), Peak);
                Object->SetNumberField(TEXT("peakDbfs"), ToDb(Peak));
                Object->SetNumberField(TEXT("rms"), Rms);
                Object->SetNumberField(TEXT("rmsDbfs"), ToDb(Rms));
                Object->SetNumberField(TEXT("leftRms"), LeftRms);
                Object->SetNumberField(TEXT("rightRms"), RightRms);
                Object->SetNumberField(TEXT("leftOverRightDb"), BalanceDb());
                Object->SetNumberField(TEXT("absDc"), AbsDC());
                if (Correlation.IsSet()) Object->SetNumberField(TEXT("correlation"), *Correlation);
                else Object->SetField(TEXT("correlation"), MakeShared<FJsonValueNull>());
                Object->SetNumberField(TEXT("clippedSamples"), Clipped);
                Object->SetBoolField(TEXT("silent"), IsSilent());
                if (bDetails)
                {
                    Object->SetNumberField(TEXT("leftPeak"), LeftPeak);
                    Object->SetNumberField(TEXT("rightPeak"), RightPeak);
                    Object->SetNumberField(TEXT("leftDc"), LeftDC);
                    Object->SetNumberField(TEXT("rightDc"), RightDC);
                    Object->SetNumberField(TEXT("firstActiveFrame"), First);
                    Object->SetNumberField(TEXT("lastActiveFrame"), Last);
                    Object->SetNumberField(TEXT("silentFrames"), QuietFrames);
                    Object->SetNumberField(TEXT("longestSilentFrames"), LongestQuiet);
                    Object->SetNumberField(TEXT("silenceThreshold"), Silence);
                }
            }

            FArray Failures(const FJsonObject& Expected) const
            {
                FArray Failed;
                auto Check = [&](const TCHAR* Key, double Actual, bool bMin, bool bDefined = true)
                {
                    double Wanted;
                    if (Expected.TryGetNumberField(Key, Wanted) && (!bDefined || (bMin ? Actual < Wanted : Actual > Wanted)))
                        Failed.Add(MakeShared<FJsonValueString>(FString(Key)));
                };
                Check(TEXT("minRmsDbfs"), ToDb(Rms), true);
                Check(TEXT("maxRmsDbfs"), ToDb(Rms), false);
                Check(TEXT("minPeakDbfs"), ToDb(Peak), true);
                Check(TEXT("maxPeakDbfs"), ToDb(Peak), false);
                Check(TEXT("leftOverRightDbMin"), BalanceDb(), true, !IsSilent());
                Check(TEXT("rightOverLeftDbMin"), -BalanceDb(), true, !IsSilent());
                Check(TEXT("maxAbsDc"), AbsDC(), false);
                Check(TEXT("minCorrelation"), Correlation.Get(0.), true, Correlation.IsSet());
                Check(TEXT("maxCorrelation"), Correlation.Get(0.), false, Correlation.IsSet());
                bool bQuiet;
                if (Expected.TryGetBoolField(TEXT("silent"), bQuiet) && bQuiet != IsSilent())
                    Failed.Add(MakeShared<FJsonValueString>(FString(TEXT("silent"))));
                return Failed;
            }
        };

        static FLevels Measure(TConstArrayView<float> Audio, int32 Begin, int32 End)
        {
            FLevels L;
            double LL = 0., RR = 0., LR = 0.;
            int32 Quiet = 0;
            for (int32 Frame = Begin; Frame < End; ++Frame)
            {
                const double Left = Audio[2 * Frame], Right = Audio[2 * Frame + 1];
                const double AL = FMath::Abs(Left), AR = FMath::Abs(Right);
                LL += Left * Left;
                RR += Right * Right;
                LR += Left * Right;
                L.LeftDC += Left;
                L.RightDC += Right;
                L.LeftPeak = FMath::Max(L.LeftPeak, AL);
                L.RightPeak = FMath::Max(L.RightPeak, AR);
                L.Clipped += int32(AL > 1.) + int32(AR > 1.);
                if (FMath::Max(AL, AR) > Silence)
                {
                    if (L.First == INDEX_NONE) L.First = Frame;
                    L.Last = Frame;
                    Quiet = 0;
                }
                else
                {
                    ++L.QuietFrames;
                    ++Quiet;
                    L.LongestQuiet = FMath::Max(L.LongestQuiet, Quiet);
                }
            }
            const double N = End - Begin;
            L.LeftDC /= N;
            L.RightDC /= N;
            L.Peak = FMath::Max(L.LeftPeak, L.RightPeak);
            L.LeftRms = FMath::Sqrt(LL / N);
            L.RightRms = FMath::Sqrt(RR / N);
            L.Rms = FMath::Sqrt((LL + RR) / (2. * N));
            const double VarL = LL / N - L.LeftDC * L.LeftDC;
            const double VarR = RR / N - L.RightDC * L.RightDC;
            if (VarL > 1.e-14 && VarR > 1.e-14 && !L.IsSilent())
                L.Correlation = FMath::Clamp((LR / N - L.LeftDC * L.RightDC) / FMath::Sqrt(VarL * VarR), -1., 1.);
            return L;
        }

        // Parallel first-order low passes at 250 and 2000 Hz. The three signals
        // sum back to the input. Their powers overlap, so report RMS, not percentages.
        static FObject BandLevels(TConstArrayView<float> Audio, int32 Rate)
        {
            const double A = 1. - std::exp(-2. * UE_DOUBLE_PI * 250. / Rate);
            const double B = 1. - std::exp(-2. * UE_DOUBLE_PI * 2000. / Rate);
            double Low[2]{}, LowMid[2]{}, Bass = 0., Mid = 0., Treble = 0.;
            for (int32 I = 0; I < Audio.Num(); ++I)
            {
                double& X = Low[I & 1];
                double& Y = LowMid[I & 1];
                X += A * (Audio[I] - X);
                Y += B * (Audio[I] - Y);
                Bass += X * X;
                Mid += (Y - X) * (Y - X);
                Treble += (Audio[I] - Y) * (Audio[I] - Y);
            }
            FObject Bands = MakeShared<FJsonObject>();
            Bands->SetStringField(TEXT("method"), TEXT("onePole250Hz2000Hz"));
            Bands->SetNumberField(TEXT("low"), FMath::Sqrt(Bass / Audio.Num()));
            Bands->SetNumberField(TEXT("mid"), FMath::Sqrt(Mid / Audio.Num()));
            Bands->SetNumberField(TEXT("high"), FMath::Sqrt(Treble / Audio.Num()));
            return Bands;
        }

        static bool QuietCoverage(const TArray<FWindow>& Checks, int32 Frames)
        {
            // Assertions may overlap and may be supplied in any order.
            int32 Covered = 0;
            while (Covered < Frames)
            {
                const int32 Before = Covered;
                for (const auto& Check : Checks)
                {
                    bool bQuiet = false;
                    if (Check.Begin <= Covered && Check.Expected->TryGetBoolField(TEXT("silent"), bQuiet) && bQuiet)
                        Covered = FMath::Max(Covered, Check.End);
                }
                if (Covered == Before) return false;
            }
            return true;
        }
    }

    bool Analyze(TConstArrayView<float> Stereo, const FScenario& Plan, FObject Result, FString& Error)
    {
        using namespace Signal;
        const int32 Frames = Stereo.Num() / 2;
        if (Stereo.IsEmpty() || Stereo.Num() % 2 != 0)
            return Fail(Result, TEXT("DSFX231"), Error, TEXT("Expected at least one complete stereo frame"));
        for (int32 I = 0; I < Stereo.Num(); ++I)
            if (!FMath::IsFinite(Stereo[I]))
            {
                Result->SetNumberField(TEXT("nonFiniteFrame"), I / 2);
                return Fail(Result, TEXT("DSFX231"), Error, FString::Printf(TEXT("Non-finite signal at frame %d"), I / 2));
            }

        Result->SetNumberField(TEXT("sampleRate"), Plan.Rate);
        Result->SetNumberField(TEXT("channels"), 2);
        Result->SetNumberField(TEXT("frames"), Frames);
        Result->SetNumberField(TEXT("durationSeconds"), double(Frames) / Plan.Rate);
        const FLevels Total = Measure(Stereo, 0, Frames);
        Total.Write(Result, true);
        Result->SetObjectField(TEXT("bandRms"), BandLevels(Stereo, Plan.Rate));
        if (Plan.WindowFrames > 0)
        {
            FArray Windows;
            for (int32 At = 0; At < Frames; At += Plan.WindowFrames)
            {
                const int32 End = FMath::Min(At + Plan.WindowFrames, Frames);
                FObject Item = MakeShared<FJsonObject>();
                Item->SetNumberField(TEXT("startFrame"), At);
                Item->SetNumberField(TEXT("endFrameExclusive"), End);
                Measure(Stereo, At, End).Write(Item, false);
                Windows.Add(MakeShared<FJsonValueObject>(Item));
            }
            Result->SetArrayField(TEXT("windows"), MoveTemp(Windows));
        }

        FArray Checks;
        int32 FirstFailure = INDEX_NONE, FirstFrame = MAX_int32;
        for (const auto& Check : Plan.Checks)
        {
            if (Check.End > Frames)
                return Fail(Result, TEXT("DSFX240"), Error, FString::Printf(
                    TEXT("expect[%d] extends past the rendered %d frames. Set durationMs to request post-roll."), Checks.Num(), Frames));
            FObject Row = MakeShared<FJsonObject>();
            Row->SetNumberField(TEXT("index"), Checks.Num());
            Row->SetNumberField(TEXT("startFrame"), Check.Begin);
            Row->SetNumberField(TEXT("endFrameExclusive"), Check.End);
            Row->SetObjectField(TEXT("expected"), Check.Expected);
            const FLevels Actual = Measure(Stereo, Check.Begin, Check.End);
            FObject Measured = MakeShared<FJsonObject>();
            Actual.Write(Measured, false);
            Row->SetObjectField(TEXT("actual"), Measured);
            FArray Failures = Actual.Failures(*Check.Expected);
            Row->SetBoolField(TEXT("passed"), Failures.IsEmpty());
            if (!Failures.IsEmpty() && Check.Begin < FirstFrame)
            {
                FirstFrame = Check.Begin;
                FirstFailure = Checks.Num();
            }
            Row->SetArrayField(TEXT("failed"), MoveTemp(Failures));
            Checks.Add(MakeShared<FJsonValueObject>(Row));
        }
        if (FirstFailure != INDEX_NONE)
        {
            Result->SetNumberField(TEXT("firstFailedIndex"), FirstFailure);
            Result->SetObjectField(TEXT("firstFailedWindow"), Checks[FirstFailure]->AsObject());
        }
        Result->SetArrayField(TEXT("assertions"), MoveTemp(Checks));
        if (Total.Clipped > 0) return Fail(Result, TEXT("DSFX233"), Error, TEXT("Samples exceed [-1, 1] before WAV conversion"));
        if (FirstFailure != INDEX_NONE)
            return Fail(Result, TEXT("DSFX243"), Error, FString::Printf(
                TEXT("expect[%d] failed at frame %d (%g ms), see firstFailedWindow"), FirstFailure, FirstFrame, 1000. * FirstFrame / Plan.Rate));
        if (Total.IsSilent() && !QuietCoverage(Plan.Checks, Frames))
            return Fail(Result, TEXT("DSFX232"), Error, TEXT("Unexpected silence. Use silent:true windows covering the complete signal to require silence."));
        Result->SetBoolField(TEXT("ok"), true);
        return true;
    }

    FObject CompareSignals(TConstArrayView<float> A, TConstArrayView<float> B)
    {
        const int32 N = FMath::Min(A.Num(), B.Num());
        int32 First = INDEX_NONE, Different = 0, PeakFrame = INDEX_NONE, Outside = 0;
        double Peak = 0., Energy = 0., PriorPeak = 0., LastPeak = 0., FramePeak = 0.;
        for (int32 I = 0; I < N; ++I)
        {
            const double Delta = double(A[I]) - B[I];
            if (FMath::AsUInt(A[I]) != FMath::AsUInt(B[I]))
            {
                if (First == INDEX_NONE) First = I / 2;
                ++Different;
            }
            FramePeak = FMath::Max(FramePeak, FMath::Abs(Delta));
            if (I % 2 == 1)
            {
                if (FramePeak > Peak) { Peak = FramePeak; PeakFrame = I / 2; }
                Outside += FramePeak > Pcm16Tolerance;
                if (I == N - 1) LastPeak = FramePeak;
                else PriorPeak = FMath::Max(PriorPeak, FramePeak);
                FramePeak = 0.;
            }
            Energy += Delta * Delta;
        }
        if (First == INDEX_NONE && A.Num() != B.Num()) First = N / 2;
        FObject Report = MakeShared<FJsonObject>();
        Report->SetNumberField(TEXT("matchedFrames"), N / 2);
        Report->SetNumberField(TEXT("frameDelta"), (B.Num() - A.Num()) / 2);
        Report->SetNumberField(TEXT("firstMismatchFrame"), First);
        Report->SetNumberField(TEXT("differentSamples"), Different);
        Report->SetNumberField(TEXT("maxAbsDelta"), Peak);
        Report->SetNumberField(TEXT("maxAbsDeltaBeforeLastFrame"), PriorPeak);
        Report->SetNumberField(TEXT("lastFrameMaxAbsDelta"), LastPeak);
        Report->SetNumberField(TEXT("peakDeltaFrame"), PeakFrame);
        Report->SetNumberField(TEXT("pcm16Tolerance"), Pcm16Tolerance);
        Report->SetNumberField(TEXT("framesOutsidePcm16Tolerance"), Outside);
        Report->SetNumberField(TEXT("rmsDelta"), N > 0 ? FMath::Sqrt(Energy / N) : 0.);
        Report->SetBoolField(TEXT("bitIdentical"), A.Num() == B.Num() && Different == 0);
        return Report;
    }
}

namespace DreamSFX::Agent
{
    bool AnalyzeStereo(TConstArrayView<float> Stereo, int32 SampleRate, const TSharedRef<FJsonObject>& Request,
        TSharedRef<FJsonObject> Result, FString& Error)
    {
        Error.Reset();
        Verification::FScenario Plan;
        Plan.Rate = SampleRate;
        Plan.FrameLimit = Stereo.Num() / 2;
        if (SampleRate < Verification::MinRate || SampleRate > Verification::MaxRate ||
            Plan.FrameLimit > SampleRate * (Verification::MaxDurationMs / 1000))
            return Verification::Fail(Result, TEXT("DSFX240"), Error, TEXT("Expected 8000-96000 Hz and at most 150 seconds"));
        if (!Verification::ParseAnalysis(*Request, Plan, Error))
            return Verification::Fail(Result, TEXT("DSFX240"), Error, Error);
        return Verification::Analyze(Stereo, Plan, Result, Error);
    }
}
