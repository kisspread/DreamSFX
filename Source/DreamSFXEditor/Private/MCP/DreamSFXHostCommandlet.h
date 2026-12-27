#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "DreamSFXHostCommandlet.generated.h"

UCLASS()
class UDreamSFXHostCommandlet final : public UCommandlet
{
    GENERATED_BODY()
public:
    UDreamSFXHostCommandlet();
    int32 Main(const FString& Params) override;
};
