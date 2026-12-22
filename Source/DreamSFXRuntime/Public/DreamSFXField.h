#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "DreamSFXField.generated.h"

/** A single contact or the aggregate of a particle stream over one observation window. */
USTRUCT(BlueprintType)
struct DREAMSFXRUNTIME_API FDreamSFXParticleEvent
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadWrite, EditAnywhere, Category="DreamSFX") FVector Position=FVector::ZeroVector;
    UPROPERTY(BlueprintReadWrite, EditAnywhere, Category="DreamSFX") FVector Normal=FVector::UpVector;
    UPROPERTY(BlueprintReadWrite, EditAnywhere, Category="DreamSFX") FName Kind;
    UPROPERTY(BlueprintReadWrite, EditAnywhere, Category="DreamSFX") FName Medium;
    UPROPERTY(BlueprintReadWrite, EditAnywhere, Category="DreamSFX") float SpeedCmS=0;
    UPROPERTY(BlueprintReadWrite, EditAnywhere, Category="DreamSFX") float EnergyJ=0;
    UPROPERTY(BlueprintReadWrite, EditAnywhere, Category="DreamSFX") float EventsPerSecond=0;
    UPROPERTY(BlueprintReadWrite, EditAnywhere, Category="DreamSFX") float WindowSeconds=.05f;
    UPROPERTY(BlueprintReadWrite, EditAnywhere, Category="DreamSFX") float Fill=0;
};

USTRUCT(BlueprintType)
struct DREAMSFXRUNTIME_API FDreamSFXZone
{
    GENERATED_BODY()
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FDreamSFXParticleEvent Signal;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FIntVector Cell=FIntVector::ZeroValue;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int32 LOD=0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") float Power=0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") float AudiblePower=0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int32 Count=0;
    bool SameSource(const FDreamSFXZone& B) const
    {
        return Cell==B.Cell && LOD==B.LOD && Signal.Kind==B.Signal.Kind && Signal.Medium==B.Signal.Medium;
    }
};

/** World-space cell reduction shared by C++ and Blueprint hosts. No audio allocation. */
UCLASS()
class DREAMSFXRUNTIME_API UDreamSFXField : public UBlueprintFunctionLibrary
{
    GENERATED_BODY()
public:
    UFUNCTION(BlueprintCallable, Category="DreamSFX", meta=(DisplayName="Group DreamSFX Particle Events"))
    static void Group(const TArray<FDreamSFXParticleEvent>& Events, FVector Listener,
        TArray<FDreamSFXZone>& Zones, float RadiusCm=3200.f, int32 Budget=5, float CellCm=90.f);
};
