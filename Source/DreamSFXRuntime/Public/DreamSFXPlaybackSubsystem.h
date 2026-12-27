#pragma once

#include "CoreMinimal.h"
#include "DreamSFXLive.h"
#include "Subsystems/WorldSubsystem.h"
#include "DreamSFXPlaybackSubsystem.generated.h"

class UAudioComponent;
class USoundAttenuation;
class USoundBase;
struct FDreamSFXPlaybackStore;

/** A lease on one playback, never an identity for the component or asset. */
USTRUCT(BlueprintType)
struct DREAMSFXRUNTIME_API FDreamSFXHandle
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int64 WorldId = 0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int32 Slot = INDEX_NONE;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int64 Generation = 0;

    /** Syntactic check only. Inspect to find out whether the sound is still running. */
    bool IsValid() const { return WorldId > 0 && Slot >= 0 && Generation > 0; }
    bool operator==(const FDreamSFXHandle&) const = default;
};

UENUM(BlueprintType)
enum class EDreamSFXPlaybackMode : uint8
{
    OneShot, Live, Loop
};

UENUM(BlueprintType)
enum class EDreamSFXSpatialMode : uint8
{
    /** UI and graphs that already place or attenuate their own stereo signal. */
    Stereo,
    /** UE applies spatialization and the specified or asset-provided attenuation. */
    World
};

UENUM(BlueprintType)
enum class EDreamSFXPlaybackState : uint8
{
    Unknown, Loading, Playing, FadingIn, Paused, FadingOut, Stopped, Ended, Cancelled, Failed
};

UENUM(BlueprintType)
enum class EDreamSFXPreloadState : uint8
{
    Unknown, Loading, Ready, Failed
};

USTRUCT(BlueprintType)
struct DREAMSFXRUNTIME_API FDreamSFXPlayRequest
{
    GENERATED_BODY()

    /** Choose exactly one of Source, SoftSource and SoundId. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") TObjectPtr<USoundBase> Source = nullptr;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") TSoftObjectPtr<USoundBase> SoftSource;
    /** Generated graph ID. Ensure the corresponding package is cooked. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") FName SoundId;
    /** Required for sustained sounds. An Actor, Component or subsystem in this world. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") TObjectPtr<UObject> Owner = nullptr;
    /** Optional idempotency key scoped to Owner. Retries return the original handle, without updating it. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") FName Key;
    /** Named graph inputs or numeric controls on a DreamSFX-wrapped Wave Player. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") TArray<FDreamSFXValue> Values;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX", meta=(ClampMin="0")) float Gain = 1.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX", meta=(ClampMin="0.01")) float Pitch = 1.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX", meta=(ClampMin="0")) float FadeInSeconds = 0.f;
    /** Continue on the UI audio path while gameplay is paused. Independent of stereo/spatial mode. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") bool bUISound = false;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") EDreamSFXSpatialMode Spatial = EDreamSFXSpatialMode::Stereo;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") FVector Location = FVector::ZeroVector;
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX") TObjectPtr<USoundAttenuation> Attenuation = nullptr;
    /** Deadline for async startup in real seconds. Does not truncate playing voices. */
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="DreamSFX", meta=(ClampMin="0.001")) float TimeoutSeconds = 5.f;
};

USTRUCT(BlueprintType)
struct DREAMSFXRUNTIME_API FDreamSFXPlaybackResult
{
    GENERATED_BODY()

    /** Accepted can include an outstanding load. This does not imply audibility. */
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") bool bAccepted = false;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FDreamSFXHandle Handle;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FName Code;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FString Message;
    /** Values submitted to the component in this batch, after clamping. */
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") TArray<FDreamSFXValue> Applied;
    /** Requested values that were clamped, keyed by name. */
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") TArray<FDreamSFXValue> Clamped;
};

USTRUCT(BlueprintType)
struct DREAMSFXRUNTIME_API FDreamSFXPlaybackInfo
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FDreamSFXHandle Handle;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") EDreamSFXPlaybackMode Mode = EDreamSFXPlaybackMode::OneShot;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") EDreamSFXPlaybackState State = EDreamSFXPlaybackState::Unknown;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FName Code;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FString Message;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FName SoundId;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FString AssetPath;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FString OwnerPath;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FName Key;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FName GraphState;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") TArray<FDreamSFXValue> Overrides;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") TArray<FDreamSFXValue> LastClamped;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") bool bActive = false;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") bool bVirtualized = false;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") bool bWavePlayer = false;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") bool bUISound = false;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") bool bTerminal = false;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") float Gain = 1.f;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") float Pitch = 1.f;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") EDreamSFXSpatialMode Spatial = EDreamSFXSpatialMode::Stereo;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FVector Location = FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") double AgeSeconds = 0.;
};

USTRUCT(BlueprintType)
struct DREAMSFXRUNTIME_API FDreamSFXPlaybackEvent
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int64 Sequence = 0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FDreamSFXHandle Handle;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") EDreamSFXPlaybackState State = EDreamSFXPlaybackState::Unknown;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") FName Code;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") double AgeSeconds = 0.;
};

USTRUCT(BlueprintType)
struct DREAMSFXRUNTIME_API FDreamSFXPlaybackStats
{
    GENERATED_BODY()

    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int32 Active = 0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int32 Loading = 0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int32 FadingOut = 0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int32 Paused = 0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int32 Virtualized = 0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int32 Idle = 0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int32 Draining = 0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int32 Registered = 0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int32 Preloads = 0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int32 VoiceBudget = 0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int32 IdleBudget = 0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int64 ComponentsCreated = 0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int64 ComponentsReused = 0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int64 BudgetRejected = 0;
    UPROPERTY(BlueprintReadOnly, Category="DreamSFX") int64 LastSequence = 0;
};

/** Game-thread playback leases. Each live handle controls exactly one component. */
UCLASS(BlueprintType)
class DREAMSFXRUNTIME_API UDreamSFXPlaybackSubsystem final : public UTickableWorldSubsystem
{
    GENERATED_BODY()

public:
    UFUNCTION(BlueprintCallable, Category="DreamSFX", meta=(DisplayName="Play DreamSFX One Shot"))
    FDreamSFXPlaybackResult PlayOneShot(const FDreamSFXPlayRequest& Request);

    UFUNCTION(BlueprintCallable, Category="DreamSFX", meta=(DisplayName="Start DreamSFX Live"))
    FDreamSFXPlaybackResult StartLive(const FDreamSFXPlayRequest& Request, FName State);

    /** A looping asset or a MetaSound with a boolean Loop input. Does not modify the asset. */
    UFUNCTION(BlueprintCallable, Category="DreamSFX", meta=(DisplayName="Start DreamSFX Loop"))
    FDreamSFXPlaybackResult StartLoop(const FDreamSFXPlayRequest& Request);

    UFUNCTION(BlueprintCallable, Category="DreamSFX", meta=(DisplayName="Update DreamSFX", AutoCreateRefTerm="Values,Clear"))
    FDreamSFXPlaybackResult UpdateWithClear(FDreamSFXHandle Handle, const TArray<FDreamSFXValue>& Values,
        FName State, const TArray<FName>& Clear);

    FDreamSFXPlaybackResult Update(FDreamSFXHandle Handle, const TArray<FDreamSFXValue>& Values,
        FName State = NAME_None, const TArray<FName>& Clear = {})
    {
        return UpdateWithClear(Handle, Values, State, Clear);
    }

    UFUNCTION(BlueprintCallable, Category="DreamSFX", meta=(DisplayName="Stop DreamSFX"))
    FDreamSFXPlaybackResult Stop(FDreamSFXHandle Handle, float FadeOutSeconds = 0.f);

    UFUNCTION(BlueprintCallable, Category="DreamSFX")
    FDreamSFXPlaybackResult SetPaused(FDreamSFXHandle Handle, bool bPause);

    UFUNCTION(BlueprintCallable, Category="DreamSFX")
    FDreamSFXPlaybackResult SetGain(FDreamSFXHandle Handle, float Gain);

    UFUNCTION(BlueprintCallable, Category="DreamSFX")
    FDreamSFXPlaybackResult SetPitch(FDreamSFXHandle Handle, float Pitch);

    UFUNCTION(BlueprintCallable, Category="DreamSFX")
    FDreamSFXPlaybackResult SetLocation(FDreamSFXHandle Handle, FVector Location);

    UFUNCTION(BlueprintCallable, Category="DreamSFX")
    FDreamSFXPlaybackInfo Inspect(FDreamSFXHandle Handle) const;

    UFUNCTION(BlueprintCallable, Category="DreamSFX")
    TArray<FDreamSFXPlaybackInfo> ListPlaybacks(bool bIncludeRecent = false) const;

    UFUNCTION(BlueprintCallable, Category="DreamSFX")
    TArray<FDreamSFXPlaybackEvent> GetEventsSince(int64 AfterSequence = 0) const;

    UFUNCTION(BlueprintPure, Category="DreamSFX")
    FDreamSFXPlaybackStats GetStats() const;

    /** The active limit includes pending loads and fading voices. Lowering it never steals existing sounds. */
    UFUNCTION(BlueprintCallable, Category="DreamSFX")
    bool SetBudgets(int32 MaxVoices, int32 MaxIdle);

    UFUNCTION(BlueprintCallable, Category="DreamSFX")
    EDreamSFXPreloadState Preload(FName SoundId);

    UFUNCTION(BlueprintCallable, Category="DreamSFX")
    bool ReleasePreload(FName SoundId);

    UFUNCTION(BlueprintCallable, Category="DreamSFX")
    EDreamSFXPreloadState PreloadAsset(TSoftObjectPtr<USoundBase> SoftSource);

    UFUNCTION(BlueprintCallable, Category="DreamSFX")
    bool ReleasePreloadedAsset(TSoftObjectPtr<USoundBase> SoftSource);

    /** Borrowed until Stop or completion. Never cache or drive this pointer across calls. */
    UAudioComponent* GetComponent(FDreamSFXHandle Handle) const;

    virtual void Initialize(FSubsystemCollectionBase& Collection) override;
    virtual void Deinitialize() override;
    virtual void OnWorldEndPlay(UWorld& InWorld) override;
    virtual void Tick(float DeltaTime) override;
    virtual bool IsTickable() const override;
    virtual bool IsTickableWhenPaused() const override { return true; }
    virtual TStatId GetStatId() const override;

protected:
    virtual bool DoesSupportWorldType(EWorldType::Type WorldType) const override;

private:
    friend struct FDreamSFXPlaybackStore;
    UPROPERTY(Transient) TArray<TObjectPtr<UAudioComponent>> Components;
    TSharedPtr<FDreamSFXPlaybackStore> Store;
};
