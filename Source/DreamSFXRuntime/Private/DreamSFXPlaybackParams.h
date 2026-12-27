#pragma once

#include "CoreMinimal.h"
#include "DreamSFXGraphIR.h"
#include "DreamSFXLive.h"

class USoundBase;
class UDreamSFXWavePlayerData;
struct FDreamSFXPlaybackResult;

namespace DreamSFX::Playback
{
    V2::FGraphPtr GraphOf(USoundBase* Source);
    const UDreamSFXWavePlayerData* WavePlayerOf(USoundBase* Source);
    bool ApplyWave(UAudioComponent* Audio, const UDreamSFXWavePlayerData& Player,
        TConstArrayView<FDreamSFXValue> Values, TConstArrayView<FName> Clear, bool bLoop,
        bool bStarting, FDreamSFXPlaybackResult& Receipt);

    // The existing component API and managed playback validate the same way. The
    // optional receipt is omitted on the direct hot path.
    bool Apply(UAudioComponent* Audio, const V2::FGraphPtr& Graph,
        TConstArrayView<FDreamSFXValue> Values, FName State, TConstArrayView<FName> Clear,
        FString& Error, FDreamSFXPlaybackResult* Receipt = nullptr);
}
