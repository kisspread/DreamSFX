#pragma once

#include "CoreMinimal.h"
#include "Engine/AssetUserData.h"
#include "DreamSFXWavePlayerData.generated.h"

/** Cooked marker for a DreamSFX Wave Player. Verify controls against the
 *  actual MetaSound before submitting, since the player remains editable. */
UCLASS()
class DREAMSFXRUNTIME_API UDreamSFXWavePlayerData final : public UAssetUserData
{
    GENERATED_BODY()

public:
    /** Original cutoff in Hz. Zero means the player has no low-pass control. */
    UPROPERTY() float LowpassHz = 0.f;
};
