#pragma once

#include "Agent/DreamSFXAgentInternal.h"

namespace DreamSFX::Agent
{
    USoundWave* ResolveWave(const FString& Path, FAgentReply& Out);
    UMetaSoundSource* MakeWavePlayer(USoundWave& Wave, UPackage* Package, FName Name, float Cutoff, FString& Error);
}
