#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "DreamSFXLive.generated.h"

class UAudioComponent;

USTRUCT(BlueprintType)
struct DREAMSFXRUNTIME_API FDreamSFXValue
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX")
    FName Name;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX")
    float Value = 0.f;
};

/** Send a complete control update to a generated DreamSFX MetaSound Source. */
UCLASS()
class DREAMSFXRUNTIME_API UDreamSFXLive : public UBlueprintFunctionLibrary
{
    GENERATED_BODY()
public:
    // Pass an authored state (e.g. idle) once to sustain a sound. None keeps the
    // current state. When requested, playback starts after the values are set.
    UFUNCTION(BlueprintCallable, Category="DreamSFX", meta=(AutoCreateRefTerm="Values", DisplayName="Drive DreamSFX"))
    static bool Drive(UAudioComponent* Audio, const TArray<FDreamSFXValue>& Values, FString& Error,
        FName State = NAME_None, bool bStartIfStopped = false);
};
