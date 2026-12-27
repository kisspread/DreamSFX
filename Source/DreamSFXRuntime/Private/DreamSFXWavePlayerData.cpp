#include "DreamSFXWavePlayerData.h"
#include "AudioParameter.h"
#include "Components/AudioComponent.h"
#include "DreamSFXPlaybackParams.h"
#include "DreamSFXPlaybackSubsystem.h"
#include "MetasoundSource.h"
#include "Sound/SoundWave.h"

namespace DreamSFX::Playback
{
    const UDreamSFXWavePlayerData* WavePlayerOf(USoundBase* Source)
    {
        if (!IsValid(Source) || !Source->IsA<UMetaSoundSource>()) return nullptr;
        return Cast<UDreamSFXWavePlayerData>(Source->GetAssetUserDataOfClass(UDreamSFXWavePlayerData::StaticClass()));
    }

    bool ApplyWave(UAudioComponent* Audio, const UDreamSFXWavePlayerData& Player,
        TConstArrayView<FDreamSFXValue> Values, TConstArrayView<FName> Clear, bool bLoop,
        bool bStarting, FDreamSFXPlaybackResult& Receipt)
    {
        auto Fail = [&](FName Code, FName Name, const TCHAR* Why)
        {
            Receipt.Code = Code;
            Receipt.Message = FString::Printf(TEXT("Wave Player input '%s': %s"), *Name.ToString(), Why);
            return false;
        };
        USoundBase* Source = IsValid(Audio) ? Audio->GetSound() : nullptr;
        if (!IsValid(Source)) return Fail(TEXT("MissingPlayer"), NAME_None, TEXT("missing source."));
        const bool bTiming = bStarting || Values.ContainsByPredicate([](const auto& V)
            { return V.Name == TEXT("LoopStartSeconds") || V.Name == TEXT("LoopDurationSeconds"); }) ||
            Clear.Contains(TEXT("LoopStartSeconds")) || Clear.Contains(TEXT("LoopDurationSeconds"));
        TArray<FAudioParameter> Defaults;
        if ((bTiming || !Clear.IsEmpty()) && !Source->GetAllDefaultParameters(Defaults))
            return Fail(TEXT("DefaultUnavailable"), TEXT("Wave"), TEXT("cannot read current MetaSound defaults."));
        auto Default = [&](FName Name)
        {
            return Defaults.FindByPredicate([Name](const auto& P) { return P.ParamName == Name; });
        };
        float Duration = 0.f;
        float MinimumLoop = 0.f;
        if (bTiming)
        {
            const auto* Parameter = Default(TEXT("Wave"));
            const auto* Wave = Parameter ? Cast<USoundWave>(Parameter->ObjectParam.Get()) : nullptr;
            if (!IsValid(Wave) || !FMath::IsFinite(Wave->Duration) || Wave->Duration <= 0.f)
                return Fail(TEXT("MissingWave"), TEXT("Wave"), TEXT("the selected page needs a finite SoundWave."));
            Duration = Wave->Duration;
            // UE 5.8 FSoundWaveProxyPlayer has a 50 ms minimum loop.
            // It computes the end from the original start even when the start
            // frame is clamped. Reject bad offsets before they reach the mixer.
            MinimumLoop = FMath::Min(.05f, Duration);
        }
        auto CheckOffset = [&](FName Name, float Value)
        {
            if (!FMath::IsFinite(Value) || Value < 0.f || Value >= Duration)
                return Fail(TEXT("InputOutOfRange"), Name, TEXT("offset must be inside the recording."));
            if (Name == TEXT("LoopStartSeconds") && Value > Duration - MinimumLoop)
                return Fail(TEXT("InputOutOfRange"), Name, TEXT("leave at least 50 ms, or start at zero for shorter clips."));
            return true;
        };
        if (bStarting)
        {
            // An editable wrapper may have been rebound to a shorter clip.
            for (const FName Name : {FName(TEXT("StartSeconds")), FName(TEXT("LoopStartSeconds"))})
            {
                if (Values.ContainsByPredicate([Name](const auto& V) { return V.Name == Name; })) continue;
                const auto* Item = Default(Name);
                if (Item && !CheckOffset(Name, Item->FloatParam)) return false;
            }
        }

        TArray<FAudioParameter> Params;
        auto Add = [&](FName Name, const float* Requested)
        {
            const bool bPitch = Name == TEXT("PitchSemitones");
            const bool bCutoff = Name == TEXT("LowpassHz") && Player.LowpassHz > 0.f;
            const bool bStart = Name == TEXT("StartSeconds");
            const bool bLoopStart = Name == TEXT("LoopStartSeconds");
            const bool bLoopDuration = Name == TEXT("LoopDurationSeconds");
            if (!(bPitch || bCutoff || bStart || bLoopStart || bLoopDuration))
                return Fail(TEXT("UnknownInput"), Name, TEXT("unknown or unavailable numeric control."));
            if (Params.ContainsByPredicate([Name](const auto& P) { return P.ParamName == Name; }))
                return Fail(TEXT("DuplicateInput"), Name, TEXT("duplicate assignment or clear."));
            if (bStart && !bStarting)
                return Fail(TEXT("StartupOnly"), Name, TEXT("set this before playback starts."));
            if ((bLoopStart || bLoopDuration) && !bLoop)
                return Fail(TEXT("NotLoop"), Name, TEXT("use StartLoop to set loop points."));

            float Value = 0.f;
            if (Requested) Value = *Requested;
            else
            {
                // User-edited wrappers can have different defaults from the
                // generated asset. Read the active page instead of guessing.
                const auto* Item = Default(Name);
                if (!Item || Item->ParamType != EAudioParameterType::Float)
                    return Fail(TEXT("DefaultUnavailable"), Name, TEXT("missing numeric default."));
                Value = Item->FloatParam;
            }
            if (!FMath::IsFinite(Value))
                return Fail(TEXT("NonFiniteInput"), Name, TEXT("a finite value is required."));
            if ((bStart || bLoopStart) && !CheckOffset(Name, Value)) return false;
            if (bLoopDuration && Value != -1.f && Value <= 0.f)
                return Fail(TEXT("InputOutOfRange"), Name, TEXT("use -1 for the whole wave or specify a positive duration."));
            if (bLoopDuration && Value > 0.f) Value = FMath::Clamp(Value, MinimumLoop, Duration);
            if (Requested && bPitch) Value = FMath::Clamp(Value, -24.f, 24.f);
            if (Requested && bCutoff) Value = FMath::Clamp(Value, 20.f, 20000.f);
            Params.Emplace(Name, Value);
            if (!Source->IsParameterValid(Params.Last()))
                return Fail(TEXT("MissingPin"), Name, TEXT("the MetaSound no longer exposes a compatible input."));
            return true;
        };
        for (const auto& Item : Values) if (!Add(Item.Name, &Item.Value)) return false;
        for (FName Name : Clear) if (!Add(Name, nullptr)) return false;
        Receipt.Applied.Reserve(Values.Num());
        for (int32 I = 0; I < Values.Num(); ++I)
        {
            Receipt.Applied.Add({Params[I].ParamName, Params[I].FloatParam});
            if (Params[I].FloatParam != Values[I].Value) Receipt.Clamped.Add(Values[I]);
        }
        if (!Params.IsEmpty()) Audio->SetParameters(MoveTemp(Params));
        return true;
    }
}
