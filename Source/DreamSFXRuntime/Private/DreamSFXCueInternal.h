#pragma once

#include "DreamSFXCue.h"

namespace DreamSFX::Cue
{
    bool ValidateSource(const FDreamSFXCueLayer& Layer, USoundBase* Source, FString& Error);
    int32 ChooseVariant(const FDreamSFXCueLayer& Layer, int32 Seed, uint32 Ordinal);
    bool SetMacros(TArray<FDreamSFXValue>& Current, TConstArrayView<FDreamSFXValue> Inputs, FString& Error);
    bool Muted(const FDreamSFXCueLayer& Layer, TConstArrayView<FDreamSFXValue> Macros);
    void Map(const FDreamSFXCueLayer& Layer, TConstArrayView<FDreamSFXValue> Macros, FDreamSFXPlayRequest& Out, bool bStart);
}
