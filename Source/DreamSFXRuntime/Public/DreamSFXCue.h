#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "DreamSFXPlaybackSubsystem.h"
#include "Engine/DataAsset.h"
#include "DreamSFXCue.generated.h"

class USoundBase;
struct FDreamSFXCueSession;
struct FStreamableHandle;

UENUM(BlueprintType)
enum class EDreamSFXCueTarget : uint8
{
    Input, Gain, Pitch
};

/** Linear remapping from one normalized macro. Gain and pitch scale the layer baseline. */
USTRUCT(BlueprintType)
struct DREAMSFXRUNTIME_API FDreamSFXCueMapping
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") FName Macro;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") EDreamSFXCueTarget Target = EDreamSFXCueTarget::Input;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") FName Input;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") float Min = 0.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") float Max = 1.f;
};

USTRUCT(BlueprintType)
struct DREAMSFXRUNTIME_API FDreamSFXCueLayer
{
    GENERATED_BODY()

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") FName Name;
    /** None matches every medium. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") FName Medium;
    /** Required for one-shots. Each event explicitly launches the matching layers. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") FName Trigger;
    /** Required for live graphs only. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") FName State;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") EDreamSFXPlaybackMode Mode = EDreamSFXPlaybackMode::OneShot;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") EDreamSFXSpatialMode Spatial = EDreamSFXSpatialMode::Stereo;
    /** Higher priorities win. Ties preserve authored layer order. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") int32 Priority = 0;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX", meta=(ClampMin="0")) float Gain = 1.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX", meta=(ClampMin="0.01")) float Pitch = 1.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX", meta=(ClampMin="0")) float FadeInSeconds = 0.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") TArray<TSoftObjectPtr<USoundBase>> Variants;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") TArray<FDreamSFXValue> Values;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") TArray<FDreamSFXCueMapping> Mappings;
};

/** A small, ordered collection of procedural and recorded sounds. */
UCLASS(BlueprintType)
class DREAMSFXRUNTIME_API UDreamSFXCue final : public UDataAsset
{
    GENERATED_BODY()

public:
    /** Macro names and their initial values in [0, 1]. */
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="DreamSFX") TArray<FDreamSFXValue> Macros;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="DreamSFX") TArray<FDreamSFXCueLayer> Layers;

#if WITH_EDITORONLY_DATA
    UPROPERTY() FString SourceFile;
#endif

    /** Check structure plus resident sound contracts without synchronous loading. */
    UFUNCTION(BlueprintCallable, Category="DreamSFX")
    bool Validate(FString& Error) const;
};

USTRUCT(BlueprintType)
struct DREAMSFXRUNTIME_API FDreamSFXCueResult
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") bool bAccepted = false;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FName Code;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FString Message;
    /** Count of current leases, including pending loads. */
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int32 Voices = 0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int32 Suppressed = 0;
};

USTRUCT(BlueprintType)
struct DREAMSFXRUNTIME_API FDreamSFXCueVoice
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FName Layer;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int32 Variant = INDEX_NONE;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FDreamSFXHandle Handle;
};

/** A single emitter for a layered cue. Use one per owner or aggregated region. */
UCLASS(BlueprintType, ClassGroup=(Audio), meta=(BlueprintSpawnableComponent))
class DREAMSFXRUNTIME_API UDreamSFXCueComponent final : public USceneComponent
{
    GENERATED_BODY()

public:
    UDreamSFXCueComponent();

    /** Choose before Start. Game audio defaults to following game pause. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") bool bUISound = false;

    UFUNCTION(BlueprintCallable, Category="DreamSFX", meta=(DisplayName="Start DreamSFX Cue", AutoCreateRefTerm="MacroInputs"))
    FDreamSFXCueResult Start(UDreamSFXCue* Cue, const TArray<FDreamSFXValue>& MacroInputs,
        FName Medium = NAME_None, int32 Seed = 0, int32 Budget = 8);

    /** Omitted macro values retain the previous setting. Medium and Budget replace their previous values. */
    UFUNCTION(BlueprintCallable, Category="DreamSFX", meta=(DisplayName="Update DreamSFX Cue", AutoCreateRefTerm="MacroInputs"))
    FDreamSFXCueResult Update(const TArray<FDreamSFXValue>& MacroInputs, FName Medium, int32 Budget);

    UFUNCTION(BlueprintCallable, Category="DreamSFX", meta=(DisplayName="Trigger DreamSFX Cue"))
    FDreamSFXCueResult Trigger(FName Event);

    UFUNCTION(BlueprintCallable, Category="DreamSFX", meta=(DisplayName="Stop DreamSFX Cue"))
    void Stop();

    /** No shared release: a component owns only its own UE streamable handle. */
    UFUNCTION(BlueprintCallable, Category="DreamSFX")
    EDreamSFXPreloadState Preload(UDreamSFXCue* Cue);

    UFUNCTION(BlueprintCallable, Category="DreamSFX")
    void ReleasePreload();

    UFUNCTION(BlueprintPure, Category="DreamSFX")
    EDreamSFXPreloadState GetPreloadState() const { return PreloadState; }

    UFUNCTION(BlueprintPure, Category="DreamSFX")
    FString GetPreloadError() const { return PreloadError; }

    UFUNCTION(BlueprintPure, Category="DreamSFX")
    FDreamSFXCueResult GetLastResult() const { return LastResult; }

    UFUNCTION(BlueprintCallable, Category="DreamSFX", meta=(DisplayName="Inspect DreamSFX Cue"))
    TArray<FDreamSFXCueVoice> Inspect() const;

protected:
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
    virtual void OnUnregister() override;
    virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction) override;

private:
    friend struct FDreamSFXCueSession;
    void CheckPreload();
    void RefreshTick();
    FDreamSFXCueResult Reconcile(FName Event, bool bUpdate);

    UPROPERTY(Transient) TObjectPtr<UDreamSFXCue> CurrentCue;
    UPROPERTY(Transient) TObjectPtr<UDreamSFXCue> PreloadCue;
    TSharedPtr<FDreamSFXCueSession> Session;
    TSharedPtr<FStreamableHandle> Stream;
    double PreloadDeadline = 0.;
    EDreamSFXPreloadState PreloadState = EDreamSFXPreloadState::Unknown;
    FString PreloadError;
    FDreamSFXCueResult LastResult;
};
