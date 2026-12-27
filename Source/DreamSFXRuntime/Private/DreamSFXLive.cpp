#include "DreamSFXLive.h"
#include "AudioParameter.h"
#include "Components/AudioComponent.h"
#include "DreamSFXGraphAsset.h"
#include "DreamSFXPlaybackParams.h"
#include "DreamSFXPlaybackSubsystem.h"
#include "Sound/SoundBase.h"

namespace DreamSFX::Playback
{
    V2::FGraphPtr GraphOf(USoundBase* Source)
    {
        const auto* Data = IsValid(Source) ? FindObjectFast<UDreamSFXGraphAsset>(Source, TEXT("DreamSFXGraph")) : nullptr;
        return Data ? Data->GetGraph() : nullptr;
    }

    bool Apply(UAudioComponent* Audio, const V2::FGraphPtr& Graph,
        TConstArrayView<FDreamSFXValue> Values, FName State, TConstArrayView<FName> Clear,
        FString& Error, FDreamSFXPlaybackResult* Receipt)
    {
        Error.Reset();
        auto Reject = [&](FName Code, FString Message)
        {
            if (Receipt) Receipt->Code = Code;
            Error = MoveTemp(Message);
            return false;
        };
        if (!IsValid(Audio) || !Graph || !Graph->Program)
            return Reject(TEXT("MissingGraph"), TEXT("Assign a generated DreamSFX MetaSound Source to the audio component."));

        // Validate the whole update before touching the component. One transmitter
        // message keeps related values in the same audio block.
        TArray<FAudioParameter> Params;
        Params.Reserve(1 + FMath::Min(Values.Num(), Graph->Inputs.Num()) + FMath::Min(Clear.Num(), Graph->Inputs.Num()));
        if (!State.IsNone())
        {
            const auto* Found = Graph->StateNames.FindByKey(State);
            if (!Found)
                return Reject(TEXT("UnknownState"), FString::Printf(TEXT("Unknown DreamSFX state '%s'."), *State.ToString()));
            Params.Emplace(TEXT("State"), Found->ToString());
        }
        auto Add = [&](FName Name, const float* Value)
        {
            const auto* Input = Graph->Inputs.FindByPredicate([&](const auto& I) { return I.Name == Name; });
            if (!Input)
                return Reject(TEXT("UnknownInput"), FString::Printf(TEXT("Unknown DreamSFX input '%s'."), *Name.ToString()));
            if (Params.ContainsByPredicate([&](const auto& P) { return P.ParamName == Name; }))
                return Reject(TEXT("DuplicateInput"), FString::Printf(TEXT("Duplicate DreamSFX input '%s'."), *Name.ToString()));
            if (Value && !FMath::IsFinite(*Value))
                return Reject(TEXT("NonFiniteInput"), FString::Printf(TEXT("Non-finite DreamSFX input '%s'."), *Name.ToString()));
            float Control = Value ? float(FMath::Clamp(double(*Value), Input->Minimum, Input->Maximum)) : Input->MetaSoundDefault();
            if (!FMath::IsFinite(Control))
                return Reject(TEXT("InputOutOfRange"), FString::Printf(TEXT("DreamSFX input '%s' exceeds float range."), *Name.ToString()));
            if (Value && Control == 0.f) Control = 0.f; // -0 may be the graph's automatic value.
            Params.Emplace(Input->Name, Control);
            return true;
        };
        for (const FDreamSFXValue& Item : Values)
            if (!Add(Item.Name, &Item.Value)) return false;
        for (const FName Name : Clear)
            if (!Add(Name, nullptr)) return false;

        if (Receipt)
        {
            Receipt->Applied.Reserve(Values.Num());
            for (int32 I = 0; I < Values.Num(); ++I)
            {
                const auto& Applied = Params[I + (State.IsNone() ? 0 : 1)];
                Receipt->Applied.Add({Applied.ParamName, Applied.FloatParam});
                if (Applied.FloatParam != Values[I].Value) Receipt->Clamped.Add(Values[I]);
            }
        }
        if (!Params.IsEmpty()) Audio->SetParameters(MoveTemp(Params));
        return true;
    }
}

bool UDreamSFXLive::Drive(UAudioComponent* Audio, const TArray<FDreamSFXValue>& Values, FString& Error,
    FName State, bool bStartIfStopped)
{
    const auto Graph = DreamSFX::Playback::GraphOf(IsValid(Audio) ? Audio->GetSound() : nullptr);
    if (!DreamSFX::Playback::Apply(Audio, Graph, Values, State, {}, Error)) return false;
    if (bStartIfStopped && !Audio->IsPlaying()) Audio->Play();
    return true;
}
