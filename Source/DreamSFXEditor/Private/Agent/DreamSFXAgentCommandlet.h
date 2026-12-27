#pragma once

#include "Commandlets/Commandlet.h"
#include "DreamSFXAgentCommandlet.generated.h"

/** Local, non-interactive entry point. A batch shares one engine process. */
UCLASS()
class UDreamSFXAgentCommandlet final : public UCommandlet
{
    GENERATED_BODY()
public:
    int32 Main(const FString& Params) override;
};
