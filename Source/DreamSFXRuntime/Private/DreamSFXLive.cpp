#include "DreamSFXLive.h"
#include "AudioParameter.h"
#include "Components/AudioComponent.h"
#include "DreamSFXGraphAsset.h"
#include "Sound/SoundBase.h"

bool UDreamSFXLive::Drive(UAudioComponent* Audio, const TArray<FDreamSFXValue>& Values, FString& Error,
    FName State, bool bStartIfStopped)
{
    Error.Reset();
    USoundBase* Source = IsValid(Audio) ? Audio->GetSound() : nullptr;
    const auto* Data = IsValid(Source) ? FindObjectFast<UDreamSFXGraphAsset>(Source, TEXT("DreamSFXGraph")) : nullptr;
    const auto Graph = Data ? Data->GetGraph() : nullptr;
    if (!Graph || !Graph->Program)
    {
        Error = TEXT("Assign a generated DreamSFX MetaSound Source to the audio component.");
        return false;
    }

    // Validate the whole update before touching the component. One transmitter
    // message keeps related values in the same audio block.
    TArray<FAudioParameter> Params;
    Params.Reserve(1 + FMath::Min(Values.Num(), Graph->Inputs.Num()));
    if (!State.IsNone())
    {
        const auto* Found = Graph->StateNames.FindByKey(State);
        if (!Found)
        {
            Error = FString::Printf(TEXT("Unknown DreamSFX state '%s'."), *State.ToString());
            return false;
        }
        Params.Emplace(TEXT("State"), Found->ToString());
    }
    for (const FDreamSFXValue& Item : Values)
    {
        const auto* Input = Graph->Inputs.FindByPredicate([&](const auto& I) { return I.Name == Item.Name; });
        if (!Input || !FMath::IsFinite(Item.Value) ||
            Params.ContainsByPredicate([&](const auto& P) { return P.ParamName == Item.Name; }))
        {
            Error = FString::Printf(TEXT("Unknown, duplicate or non-finite DreamSFX input '%s'."), *Item.Name.ToString());
            return false;
        }
        Params.Emplace(Input->Name, float(FMath::Clamp(double(Item.Value), Input->Minimum, Input->Maximum)));
    }
    if (!Params.IsEmpty()) Audio->SetParameters(MoveTemp(Params));
    if (bStartIfStopped && !Audio->IsPlaying()) Audio->Play();
    return true;
}
