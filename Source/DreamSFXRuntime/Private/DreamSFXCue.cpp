#include "DreamSFXCue.h"
#include "AudioParameter.h"
#include "DreamSFXCueInternal.h"
#include "DreamSFXPlaybackParams.h"
#include "DreamSFXWavePlayerData.h"
#include "MetasoundSource.h"
#include "Misc/Crc.h"
#include "Misc/PackageName.h"
#include "Sound/SoundBase.h"

namespace DreamSFX::Cue
{
    static bool Unit(float Value) { return FMath::IsFinite(Value) && Value >= 0.f && Value <= 1.f; }

    static bool Fail(FString& Error, FName Layer, const FString& Reason)
    {
        Error = FString::Printf(TEXT("Cue layer '%s': %s"), *Layer.ToString(), *Reason);
        return false;
    }

    bool ValidateSource(const FDreamSFXCueLayer& Layer, USoundBase* Source, FString& Error)
    {
        if (!IsValid(Source) || !Source->IsPlayable()) return Fail(Error, Layer.Name, TEXT("expected a playable sound."));
        const auto Graph = Playback::GraphOf(Source);
        const auto* Player = Playback::WavePlayerOf(Source);
        if (Layer.Mode == EDreamSFXPlaybackMode::Live &&
            (!Graph || !Graph->Program || !Graph->StateNames.Contains(Layer.State)))
            return Fail(Error, Layer.Name, FString::Printf(TEXT("missing live graph or state '%s'."), *Layer.State.ToString()));
        if (Layer.Mode == EDreamSFXPlaybackMode::OneShot && Source->IsLooping())
            return Fail(Error, Layer.Name, TEXT("one-shot variants must be finite."));
        if (Layer.Mode == EDreamSFXPlaybackMode::Loop && !Source->IsLooping() &&
            (!Source->IsA<UMetaSoundSource>() || !Source->IsParameterValid(FAudioParameter(TEXT("Loop"), true))))
            return Fail(Error, Layer.Name, TEXT("expected a looping sound or a MetaSound with a bool Loop input."));

        float Duration = -1.f;
        auto Check = [&](FName Name, float A, float B, bool bMapped)
        {
            const float Low = FMath::Min(A, B);
            const float High = FMath::Max(A, B);
            if (Graph)
            {
                const auto* In = Graph->Inputs.FindByPredicate([Name](const auto& P) { return P.Name == Name; });
                return In && Low >= float(In->Minimum) && High <= float(In->Maximum);
            }
            if (!Player || !Source->IsParameterValid(FAudioParameter(Name, A))) return false;
            if (Name == TEXT("PitchSemitones")) return Low >= -24.f && High <= 24.f;
            if (Name == TEXT("LowpassHz")) return Player->LowpassHz > 0.f && Low >= 20.f && High <= 20000.f;
            if (Duration < 0.f)
            {
                auto* Meta = CastChecked<UMetaSoundSource>(Source);
                if (!Meta->IsRegistered() && !IsRunningCookCommandlet()) Meta->InitResources();
                TArray<FAudioParameter> Defaults;
                if (!Source->GetAllDefaultParameters(Defaults)) return false;
                const auto* Parameter = Defaults.FindByPredicate([](const auto& P) { return P.ParamName == TEXT("Wave"); });
                const auto* Wave = Parameter ? Cast<USoundWave>(Parameter->ObjectParam.Get()) : nullptr;
                if (!IsValid(Wave) || !FMath::IsFinite(Wave->Duration) || Wave->Duration <= 0.f) return false;
                Duration = Wave->Duration;
            }
            if (Name == TEXT("StartSeconds"))
                return Low >= 0.f && High < Duration && (!bMapped || Layer.Mode == EDreamSFXPlaybackMode::OneShot);
            if (Layer.Mode != EDreamSFXPlaybackMode::Loop) return false;
            const float Smallest = FMath::Min(.05f, Duration);
            if (Name == TEXT("LoopStartSeconds")) return Low >= 0.f && High <= Duration - Smallest;
            if (Name == TEXT("LoopDurationSeconds"))
                return (Low == -1.f && High == -1.f) || (Low >= Smallest && High <= Duration);
            return false;
        };
        for (const FDreamSFXValue& Item : Layer.Values)
            if (!Check(Item.Name, Item.Value, Item.Value, false))
                return Fail(Error, Layer.Name, FString::Printf(TEXT("invalid input or fixed value '%s' on %s."),
                    *Item.Name.ToString(), *Source->GetPathName()));
        for (const auto& Mapping : Layer.Mappings)
            if (Mapping.Target == EDreamSFXCueTarget::Input && !Check(Mapping.Input, Mapping.Min, Mapping.Max, true))
                return Fail(Error, Layer.Name, FString::Printf(TEXT("invalid input or mapping range '%s' on %s."),
                    *Mapping.Input.ToString(), *Source->GetPathName()));
        return true;
    }

    int32 ChooseVariant(const FDreamSFXCueLayer& Layer, int32 Seed, uint32 Ordinal)
    {
        // FName indices can differ across processes. Use the authored spelling
        // and an event counter local to this layer, independent of pool order.
        const uint32 Salt = FCrc::StrCrc32(*Layer.Name.ToString().ToLower(), uint32(Seed));
        FRandomStream Random(int32(Salt ^ (Ordinal * 0x9e3779b9u)));
        return Random.RandHelper(Layer.Variants.Num());
    }

    bool SetMacros(TArray<FDreamSFXValue>& Current, TConstArrayView<FDreamSFXValue> Inputs, FString& Error)
    {
        TArray<FDreamSFXValue> Next = Current;
        for (int32 I = 0; I < Inputs.Num(); ++I)
        {
            const auto& Item = Inputs[I];
            auto* Target = Next.FindByPredicate([&](const auto& V) { return V.Name == Item.Name; });
            if (!Target || !Unit(Item.Value) ||
                Inputs.Left(I).ContainsByPredicate([&](const auto& V) { return V.Name == Item.Name; }))
            {
                Error = FString::Printf(TEXT("Macro '%s' must be declared, unique in the batch and within [0,1]."), *Item.Name.ToString());
                return false;
            }
            Target->Value = Item.Value;
        }
        Current = MoveTemp(Next);
        return true;
    }

    static float Evaluate(const FDreamSFXCueMapping& Mapping, TConstArrayView<FDreamSFXValue> Macros)
    {
        const auto* Found = Macros.FindByPredicate([&](const auto& V) { return V.Name == Mapping.Macro; });
        check(Found); // Validated when the session snapshots its cue.
        return float(FMath::Lerp(double(Mapping.Min), double(Mapping.Max), double(Found->Value)));
    }

    bool Muted(const FDreamSFXCueLayer& Layer, TConstArrayView<FDreamSFXValue> Macros)
    {
        if (Layer.Gain == 0.f) return true;
        for (const auto& Mapping : Layer.Mappings)
            if (Mapping.Target == EDreamSFXCueTarget::Gain) return Layer.Gain * Evaluate(Mapping, Macros) == 0.f;
        return false;
    }

    void Map(const FDreamSFXCueLayer& Layer, TConstArrayView<FDreamSFXValue> Macros, FDreamSFXPlayRequest& Out, bool bStart)
    {
        Out.Gain = Layer.Gain;
        Out.Pitch = Layer.Pitch;
        if (bStart) Out.Values = Layer.Values;
        for (const auto& Mapping : Layer.Mappings)
        {
            const float Value = Evaluate(Mapping, Macros);
            if (Mapping.Target == EDreamSFXCueTarget::Gain) Out.Gain *= Value;
            else if (Mapping.Target == EDreamSFXCueTarget::Pitch) Out.Pitch *= Value;
            else Out.Values.Add({Mapping.Input, Value});
        }
    }
}

bool UDreamSFXCue::Validate(FString& Error) const
{
    using namespace DreamSFX::Cue;
    Error.Reset();
    if (Macros.Num() > 16 || Layers.IsEmpty() || Layers.Num() > 32)
    {
        Error = TEXT("Expected up to 16 macros and 1 to 32 layers.");
        return false;
    }
    TSet<FName> MacroNames, LayerNames;
    for (const auto& M : Macros)
    {
        if (M.Name.IsNone() || MacroNames.Contains(M.Name) || !Unit(M.Value))
        {
            Error = FString::Printf(TEXT("Expected a unique macro '%s' with a default in [0,1]."), *M.Name.ToString());
            return false;
        }
        MacroNames.Add(M.Name);
    }

    int32 Count = 0;
    for (const auto& L : Layers)
    {
        auto Reject = [&](const FString& Reason) { return Fail(Error, L.Name, Reason); };
        if (L.Name.IsNone() || LayerNames.Contains(L.Name)) return Reject(TEXT("expected a unique layer name."));
        LayerNames.Add(L.Name);
        if ((L.Mode != EDreamSFXPlaybackMode::OneShot && L.Mode != EDreamSFXPlaybackMode::Loop && L.Mode != EDreamSFXPlaybackMode::Live) ||
            (L.Spatial != EDreamSFXSpatialMode::Stereo && L.Spatial != EDreamSFXSpatialMode::World))
            return Reject(TEXT("invalid playback or spatial mode."));
        if ((L.Mode == EDreamSFXPlaybackMode::Live) != !L.State.IsNone())
            return Reject(TEXT("set an initial state on live layers only."));
        if ((L.Mode == EDreamSFXPlaybackMode::OneShot) != !L.Trigger.IsNone())
            return Reject(TEXT("set a trigger on one-shot layers only."));
        if (!FMath::IsFinite(L.Gain) || L.Gain < 0.f || !FMath::IsFinite(L.FadeInSeconds) || L.FadeInSeconds < 0.f ||
            !FMath::IsFinite(L.Pitch) || L.Pitch <= 0.f)
            return Reject(TEXT("expected non-negative gain and fade-in, and positive pitch."));
        TSet<FName> Inputs;
        for (const auto& Value : L.Values)
        {
            if (Value.Name.IsNone() || Inputs.Contains(Value.Name) || !FMath::IsFinite(Value.Value))
                return Reject(TEXT("expected unique, named finite values."));
            Inputs.Add(Value.Name);
        }
        TSet<EDreamSFXCueTarget> Scales;
        for (const auto& M : L.Mappings)
        {
            if (!MacroNames.Contains(M.Macro) || !FMath::IsFinite(M.Min) || !FMath::IsFinite(M.Max))
                return Reject(FString::Printf(TEXT("expected a declared macro '%s' and finite mapping endpoints."), *M.Macro.ToString()));
            if (M.Target == EDreamSFXCueTarget::Input)
            {
                if (M.Input.IsNone() || Inputs.Contains(M.Input)) return Reject(TEXT("expected one writer per named input."));
                Inputs.Add(M.Input);
            }
            else
            {
                if ((M.Target != EDreamSFXCueTarget::Pitch && M.Target != EDreamSFXCueTarget::Gain) ||
                    !M.Input.IsNone() || Scales.Contains(M.Target)) return Reject(TEXT("invalid or duplicate gain/pitch mapping."));
                Scales.Add(M.Target);
                const bool bPitch = M.Target == EDreamSFXCueTarget::Pitch;
                const float Low = FMath::Min(M.Min, M.Max);
                const float High = FMath::Max(M.Min, M.Max);
                if (Low < 0.f || (bPitch && L.Pitch * Low <= 0.f) || !FMath::IsFinite(High * (bPitch ? L.Pitch : L.Gain)))
                    return Reject(TEXT("expected finite, non-negative gain and positive pitch factors."));
            }
        }
        if (Inputs.Num() > 8) return Reject(TEXT("at most eight named inputs including fixed values."));
        if (L.Variants.IsEmpty() || L.Variants.Num() > 16 || (Count += L.Variants.Num()) > 128)
            return Reject(TEXT("expected 1 to 16 variants per layer and at most 128 references per cue."));
        for (const auto& Ref : L.Variants)
        {
            const auto Path = Ref.ToSoftObjectPath();
            if (!Path.IsAsset() || !FPackageName::IsValidObjectPath(Path.ToString()))
                return Reject(TEXT("expected a soft reference to a sound asset."));
            if (auto* Sound = Ref.Get(); Sound && !ValidateSource(L, Sound, Error)) return false;
        }
    }
    return true;
}
