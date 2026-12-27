#include "DreamSFXPlaybackSubsystem.h"

#include "AudioParameter.h"
#include "Components/AudioComponent.h"
#include "DreamSFXGraphAsset.h"
#include "DreamSFXPlaybackParams.h"
#include "Engine/AssetManager.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "MetasoundSource.h"
#include "Misc/PackageName.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundBase.h"
#include "UObject/StrongObjectPtr.h"

namespace DreamSFX::Playback
{
    using EState = EDreamSFXPlaybackState;
    using EMode = EDreamSFXPlaybackMode;
    using EPreload = EDreamSFXPreloadState;
    using FResult = FDreamSFXPlaybackResult;

    static constexpr int32 HistoryLimit = 64;
    static constexpr int32 EventLimit = 256;
    static constexpr int32 PreloadLimit = 32;
    static constexpr int32 BudgetLimit = 256;
    static int64 NextWorldId = 0; // All subsystem operations are game thread only.

    static FResult Reject(FName Code, const TCHAR* Text, FDreamSFXHandle Handle = {})
    {
        FResult R;
        R.Code = Code;
        R.Message = Text;
        R.Handle = Handle;
        return R;
    }

    static FResult Accept(FDreamSFXHandle Handle, FName Code = TEXT("Accepted"))
    {
        FResult R;
        R.bAccepted = true;
        R.Handle = Handle;
        R.Code = Code;
        return R;
    }

    static FSoftObjectPath PathFor(FName Id)
    {
        if (Id.IsNone()) return {};
        const FString Text = Id.ToString().ToLower();
        if (Text.Len() > 96) return {};
        for (TCHAR Ch : Text)
            if (!(Ch >= 'a' && Ch <= 'z') && !(Ch >= '0' && Ch <= '9') && Ch != '-' && Ch != '_' && Ch != '.') return {};
        const FString Package = V2::GraphPackageName(Id);
        return FSoftObjectPath(Package + TEXT(".") + FPackageName::GetLongPackageAssetName(Package));
    }

    static bool ValidSoftPath(const FSoftObjectPath& Path)
    {
        return Path.IsValid() && Path.IsAsset() && FPackageName::IsValidObjectPath(Path.ToString());
    }

    static bool Positive(float Value) { return FMath::IsFinite(Value) && Value > 0.f; }
    static bool NonNegative(float Value) { return FMath::IsFinite(Value) && Value >= 0.f; }

    static void Prepare(USoundBase* Source)
    {
        if (auto* Meta = Cast<UMetaSoundSource>(Source); Meta && !Meta->IsRegistered() && !IsRunningCookCommandlet())
            Meta->InitResources();
    }

    static FResult PendingInputs(TConstArrayView<FDreamSFXValue> Values, FDreamSFXHandle H)
    {
        if (Values.Num() > 8) return Reject(TEXT("TooManyInputs"), TEXT("Too many pending inputs."), H);
        for (int32 I = 0; I < Values.Num(); ++I)
        {
            const auto& Value = Values[I];
            if (Value.Name.IsNone() || !FMath::IsFinite(Value.Value))
                return Reject(TEXT("InvalidInput"), TEXT("Supply finite, named input values."), H);
            for (int32 J = 0; J < I; ++J)
                if (Value.Name == Values[J].Name)
                    return Reject(TEXT("DuplicateInput"), TEXT("Duplicate pending input."), H);
        }
        return Accept(H, TEXT("Queued"));
    }

    static void Merge(TArray<FDreamSFXValue>& Values, TConstArrayView<FDreamSFXValue> Updates, TConstArrayView<FName> Clear)
    {
        for (FName Name : Clear)
            Values.RemoveAll([Name](const auto& Item) { return Item.Name == Name; });
        for (const auto& Value : Updates)
        {
            auto* Found = Values.FindByPredicate([&](const auto& Item) { return Item.Name == Value.Name; });
            if (Found) *Found = Value;
            else Values.Add(Value);
        }
    }

    static EState ComponentState(const UAudioComponent& Audio)
    {
        switch (Audio.GetPlayState())
        {
            case EAudioComponentPlayState::FadingIn: return EState::FadingIn;
            case EAudioComponentPlayState::Paused: return EState::Paused;
            case EAudioComponentPlayState::FadingOut: return EState::FadingOut;
            case EAudioComponentPlayState::Playing: return EState::Playing;
            default: return EState::Stopped;
        }
    }

    // Poll completion on the game thread. No pending load delegate can outlive
    // its voice or dereference a recycled slot after cancellation.
    struct FLoad
    {
        TSharedPtr<FStreamableHandle> Stream;
        double Deadline = 0.;
        FName ExpectedId;
        EPreload PreloadState = EPreload::Loading;

        bool Begin(const FSoftObjectPath& Path, FName Id, double InDeadline)
        {
            Deadline = InDeadline;
            ExpectedId = Id;
            if (UAssetManager::IsInitialized())
                Stream = UAssetManager::GetStreamableManager().RequestAsyncLoad(Path);
            return Stream.IsValid();
        }

        void Release()
        {
            if (Stream.IsValid())
            {
                if (Stream->IsLoadingInProgress()) Stream->CancelHandle();
                else if (Stream->IsActive()) Stream->ReleaseHandle();
                Stream.Reset();
            }
        }

        EPreload Poll(USoundBase*& Out) const
        {
            if (!Stream || !Stream->IsActive() || Stream->HasError()) return EPreload::Failed;
            if (!Stream->HasLoadCompleted()) return EPreload::Loading;
            Out = Stream->GetLoadedAsset<USoundBase>();
            if (!IsValid(Out)) return EPreload::Failed;
            if (!ExpectedId.IsNone())
            {
                const auto Graph = GraphOf(Out);
                if (!Graph || !Graph->Program || Graph->Id != ExpectedId) return EPreload::Failed;
            }
            return EPreload::Ready;
        }

        EPreload Warm()
        {
            if (PreloadState == EPreload::Loading)
            {
                USoundBase* Asset = nullptr;
                PreloadState = Poll(Asset);
                if (PreloadState == EPreload::Ready) Prepare(Asset);
                if (PreloadState == EPreload::Loading && FPlatformTime::Seconds() >= Deadline)
                {
                    Release();
                    PreloadState = EPreload::Failed;
                }
            }
            return PreloadState;
        }
    };

    struct FParked
    {
        TWeakObjectPtr<UAudioComponent> Component;
        double Deadline = 0.;
        UAudioComponent* Get() const { return Component.Get(); }
    };

    struct FVoice
    {
        FDreamSFXPlaybackInfo Info;
        TWeakObjectPtr<UObject> Owner;
        TWeakObjectPtr<UAudioComponent> Audio;
        FDelegateHandle FinishedDelegate;
        FLoad Load;
        TStrongObjectPtr<USoundAttenuation> Attenuation;
        TArray<FDreamSFXValue> Pending;
        double CreatedAt = 0.;
        double FadeDeadline = 0.;
        float FadeIn = 0.f;
        bool bSawFinished = false;
        bool bOwnerBeganPlay = false;

        bool Occupied() const { return Info.Handle.IsValid(); }
        bool Fading() const { return FadeDeadline > 0.; }
        // UE suspends non-UI audio during a game pause. Its fade watchdog
        // must not expire while the device intentionally advances by zero.
        double FadeTime(const UWorld& World) const
        {
            return Info.bUISound ? FPlatformTime::Seconds() : World.GetAudioTimeSeconds();
        }
        bool HasOwner() const { return !Info.OwnerPath.IsEmpty(); }
        bool OwnerExpired(UWorld* World)
        {
            if (!HasOwner()) return false;
            const UObject* Object = Owner.Get();
            if (!Object || Object->GetWorld() != World) return true;
            if (const AActor* Actor = Cast<AActor>(Object))
            {
                if (Actor->HasActorBegunPlay()) bOwnerBeganPlay = true;
                return Actor->IsActorBeingDestroyed() || (bOwnerBeganPlay && !Actor->HasActorBegunPlay());
            }
            return false;
        }

        FDreamSFXPlaybackInfo Snapshot() const
        {
            FDreamSFXPlaybackInfo Out = Info;
            Out.AgeSeconds = FPlatformTime::Seconds() - CreatedAt;
            if (const UAudioComponent* Component = Audio.Get())
            {
                Out.bActive = Component->IsActive();
                Out.bVirtualized = Out.bActive && Component->IsVirtualized();
                Out.State = ComponentState(*Component);
            }
            return Out;
        }
    };
}

using namespace DreamSFX::Playback;

struct FDreamSFXPlaybackStore final : TSharedFromThis<FDreamSFXPlaybackStore>
{
    UDreamSFXPlaybackSubsystem& System;
    const int64 WorldId = ++NextWorldId;
    int64 NextGeneration = 0;
    int32 Count = 0;
    bool bClosed = false;
    FDreamSFXPlaybackStats Stats;
    TArray<FVoice> Voices;
    TArray<FParked> Idle, Draining;
    TMap<FSoftObjectPath, FLoad> Preloads;
    TArray<FDreamSFXPlaybackInfo> History;
    TArray<FDreamSFXPlaybackEvent> Events;

    explicit FDreamSFXPlaybackStore(UDreamSFXPlaybackSubsystem& InSystem) : System(InSystem)
    {
        Stats.VoiceBudget = 32;
        Stats.IdleBudget = 8;
    }

    FVoice* Find(FDreamSFXHandle Handle)
    {
        if (Handle.WorldId != WorldId || !Voices.IsValidIndex(Handle.Slot)) return nullptr;
        FVoice& Voice = Voices[Handle.Slot];
        return Voice.Info.Handle == Handle ? &Voice : nullptr;
    }

    const FDreamSFXPlaybackInfo* Recent(FDreamSFXHandle Handle) const
    {
        return History.FindByPredicate([&](const auto& V) { return V.Handle == Handle; });
    }

    void Record(FVoice& Voice, EState State, FName Code)
    {
        Voice.Info.State = State;
        Voice.Info.Code = Code;
        FDreamSFXPlaybackEvent& E = Events.Num() < EventLimit
            ? Events.AddDefaulted_GetRef() : Events[Stats.LastSequence % EventLimit];
        E.Sequence = ++Stats.LastSequence;
        E.Handle = Voice.Info.Handle;
        E.State = State;
        E.Code = Code;
        E.AgeSeconds = FPlatformTime::Seconds() - Voice.CreatedAt;
    }

    void Discard(UAudioComponent* Audio)
    {
        // An external component teardown invalidates the slot's weak pointer
        // before the world's tracked TObjectPtr array is compacted by GC.
        if (!Audio)
        {
            System.Components.RemoveAllSwap([](const auto& P) { return !IsValid(P.Get()); }, EAllowShrinking::No);
            return;
        }
        System.Components.RemoveSingleSwap(Audio);
        if (IsValid(Audio)) Audio->DestroyComponent();
    }

    UAudioComponent* Acquire()
    {
        while (!Idle.IsEmpty())
        {
            if (UAudioComponent* Audio = Idle.Pop(EAllowShrinking::No).Get())
            {
                if (Audio->IsRegistered() && !Audio->IsActive() && Audio->ActiveCount == 0)
                {
                    ++Stats.ComponentsReused;
                    return Audio;
                }
                Discard(Audio);
            }
            else Discard(nullptr);
        }
        // A same-frame replacement must not inflate a bounded emitter pool
        // while the old component awaits its stop acknowledgement. Retire the
        // pending object before allocating an independent component ID.
        if (!Draining.IsEmpty()) Discard(Draining.Pop(EAllowShrinking::No).Get());
        UWorld* World = System.GetWorld();
        UAudioComponent* Audio = NewObject<UAudioComponent>(World, NAME_None, RF_Transient);
        Audio->bAutoActivate = false;
        Audio->bAutoDestroy = false;
        Audio->bCanPlayMultipleInstances = false;
        Audio->RegisterComponentWithWorld(World);
        if (!IsValid(Audio) || !Audio->IsRegistered())
        {
            if (IsValid(Audio)) Audio->DestroyComponent();
            return nullptr;
        }
        System.Components.Add(Audio);
        ++Stats.ComponentsCreated;
        return Audio;
    }

    void Recycle(UAudioComponent* Audio)
    {
        if (bClosed || Idle.Num() + Draining.Num() >= Stats.IdleBudget || !Audio->IsRegistered())
        {
            Discard(Audio);
            return;
        }
        // Stop immediately clears IsActive, but the audio thread can still have
        // a completion in flight. Do not lend this component to a new generation.
        if (Audio->ActiveCount > 0)
        {
            Draining.Add({Audio, FPlatformTime::Seconds() + 2.});
            return;
        }
        Audio->SetPaused(false);
        Audio->ResetParameters();
        Audio->SetSound(nullptr);
        Audio->SetAttenuationSettings(nullptr);
        Audio->bIsVirtualized = false;
        Idle.Add({Audio, 0.});
    }

    void Drain()
    {
        for (int32 I = Draining.Num() - 1; I >= 0; --I)
        {
            UAudioComponent* Audio = Draining[I].Get();
            if (Audio && Audio->ActiveCount > 0 && System.GetWorld()->GetAudioDeviceRaw() &&
                FPlatformTime::Seconds() < Draining[I].Deadline) continue;
            Draining.RemoveAtSwap(I, 1, EAllowShrinking::No);
            if (Audio && !Audio->IsActive() && Audio->ActiveCount == 0) Recycle(Audio);
            else Discard(Audio);
        }
    }

    void Finished(UAudioComponent* Audio, FDreamSFXHandle Handle)
    {
        if (FVoice* V = Find(Handle); V && V->Audio.Get() == Audio) V->bSawFinished = true;
    }

    void End(FVoice& V, EState State, FName Code, FString Message = {})
    {
        Record(V, State, Code);
        V.Info.bTerminal = true;
        V.Info.bActive = false;
        V.Info.bVirtualized = false;
        V.Info.Message = MoveTemp(Message);
        V.Info.AgeSeconds = FPlatformTime::Seconds() - V.CreatedAt;
        if (History.Num() == HistoryLimit) History.RemoveAt(0, 1, EAllowShrinking::No);
        History.Add(MoveTemp(V.Info));
        V.Load.Release();
        UAudioComponent* Audio = V.Audio.Get();
        const bool bLostComponent = !Audio && !V.Audio.IsExplicitlyNull();
        const FDelegateHandle Delegate = V.FinishedDelegate;
        V = FVoice{};
        --Count;
        if (Audio)
        {
            Audio->OnAudioFinishedNative.Remove(Delegate);
            Audio->Stop();
            Recycle(Audio);
        }
        else if (bLostComponent) Discard(nullptr);
    }

    static void SaveReceipt(FVoice& V, const FResult& Result, FName State, TConstArrayView<FName> Clear)
    {
        Merge(V.Info.Overrides, Result.Applied, Clear);
        if (!State.IsNone()) V.Info.GraphState = State;
        V.Info.LastClamped = Result.Clamped;
    }

    FResult Launch(FVoice& V, USoundBase* Source)
    {
        const FDreamSFXHandle H = V.Info.Handle;
        const auto Mode = V.Info.Mode;
        if (!IsValid(Source) || !Source->IsPlayable()) return Reject(TEXT("InvalidSource"), TEXT("Sound is not playable."), H);
        const auto Graph = GraphOf(Source);
        if (!V.Info.SoundId.IsNone() && (!Graph || Graph->Id != V.Info.SoundId))
            return Reject(TEXT("WrongGraph"), TEXT("Loaded asset does not match the requested DreamSFX ID."), H);
        if (!Graph && FindObjectFast<UDreamSFXGraphAsset>(Source, TEXT("DreamSFXGraph")))
            return Reject(TEXT("MissingGraph"), TEXT("DreamSFX graph payload is unreadable. Rebuild the asset."), H);
        if (Graph) V.Info.SoundId = Graph->Id;
        const auto* Player = Graph ? nullptr : WavePlayerOf(Source);
        V.Info.bWavePlayer = Player != nullptr;
        const bool bIsMetaSound = Source->IsA<UMetaSoundSource>();
        const bool bLoopInput = bIsMetaSound && Source->IsParameterValid(FAudioParameter(TEXT("Loop"), true));
        if (Mode == EMode::OneShot && Source->IsLooping())
            return Reject(TEXT("NotFinite"), TEXT("Use StartLoop for a looping sound."), H);
        if (Mode == EMode::Loop && !Source->IsLooping() && !bLoopInput)
            return Reject(TEXT("MissingLoop"), TEXT("Use a looping asset or a MetaSound exposing a bool Loop input."), H);
        if (!Graph && Mode == EMode::Live)
            return Reject(TEXT("MissingGraph"), TEXT("Only generated DreamSFX graphs accept live states."), H);
        if (!Graph && !Player && !V.Pending.IsEmpty())
            return Reject(TEXT("MissingGraph"), TEXT("Named inputs require a DreamSFX graph or a wrapped Wave Player."), H);
        UWorld* World = System.GetWorld();
        if (!World->AllowAudioPlayback() || !World->GetAudioDeviceRaw())
            return Reject(TEXT("NoAudioDevice"), TEXT("This world cannot play audio."), H);

        Prepare(Source);
        Drain();
        UAudioComponent* Audio = Acquire();
        if (!Audio) return Reject(TEXT("RegistrationFailed"), TEXT("Cannot register an audio component."), H);
        V.Audio = Audio;
        Audio->bAllowSpatialization = V.Info.Spatial == EDreamSFXSpatialMode::World;
        Audio->SetUISound(V.Info.bUISound);
        Audio->SetAttenuationSettings(V.Attenuation.Get());
        Audio->SetWorldLocation(V.Info.Location);
        Audio->SetVolumeMultiplier(V.Info.Gain);
        Audio->SetPitchMultiplier(V.Info.Pitch);
        Audio->SetSound(Source);
        V.Attenuation.Reset();
        V.Load.Release();
        FResult Result;
        Result.Handle = H;
        if (Graph && !Apply(Audio, Graph, V.Pending, V.Info.GraphState, {}, Result.Message, &Result))
            return Result;
        if (Player && !ApplyWave(Audio, *Player, V.Pending, {}, Mode == EMode::Loop, true, Result))
            return Result;
        if (bLoopInput) Audio->SetBoolParameter(TEXT("Loop"), Mode == EMode::Loop);
        V.Pending.Reset();
        SaveReceipt(V, Result, V.Info.GraphState, {});
        V.FinishedDelegate = Audio->OnAudioFinishedNative.AddSP(AsShared(), &FDreamSFXPlaybackStore::Finished, H);
        if (V.FadeIn > 0.f) Audio->FadeIn(V.FadeIn);
        else Audio->Play();
        if (!Audio->IsActive()) return Reject(TEXT("StartUnconfirmed"), TEXT("UE did not activate the audio component."), H);
        Result.bAccepted = true;
        Result.Code = TEXT("ComponentActive");
        Record(V, ComponentState(*Audio), Result.Code);
        return Result;
    }

    FResult Begin(const FDreamSFXPlayRequest& R, EMode Mode, FName State)
    {
        check(IsInGameThread());
        UWorld* World = System.GetWorld();
        if (bClosed || !IsValid(World) || World->bIsTearingDown)
            return Reject(TEXT("WorldClosed"), TEXT("This world is shutting down."));
        const bool bHasSource = R.Source != nullptr;
        const bool bHasId = !R.SoundId.IsNone();
        if (int32(bHasSource) + int32(bHasId) + int32(!R.SoftSource.IsNull()) != 1)
            return Reject(TEXT("InvalidSource"), TEXT("Set exactly one of Source, SoftSource, SoundId."));
        if (bHasSource && !IsValid(R.Source.Get()))
            return Reject(TEXT("InvalidSource"), TEXT("Source has expired."));
        if (Mode == EMode::Live && State.IsNone())
            return Reject(TEXT("MissingState"), TEXT("StartLive requires an explicit initial state."));
        if ((Mode != EMode::OneShot || !R.Key.IsNone()) && !R.Owner)
            return Reject(TEXT("MissingOwner"), TEXT("Supply an owner for a sustained or keyed sound."));
        if (R.Owner && (!IsValid(R.Owner.Get()) || R.Owner->GetWorld() != World))
            return Reject(TEXT("WrongOwner"), TEXT("Owner must belong to this world."));
        const AActor* Actor = Cast<AActor>(R.Owner.Get());
        if (Actor && Actor->IsActorBeingDestroyed())
            return Reject(TEXT("OwnerEnded"), TEXT("Owner is being destroyed."));
        if (!NonNegative(R.Gain) || !Positive(R.Pitch) || !NonNegative(R.FadeInSeconds) ||
            !Positive(R.TimeoutSeconds) || R.Location.ContainsNaN())
            return Reject(TEXT("InvalidSettings"), TEXT("Check finite location, non-negative gain and fade, positive pitch and timeout."));
        if (R.Spatial != EDreamSFXSpatialMode::World && R.Attenuation)
            return Reject(TEXT("SpatialMismatch"), TEXT("Attenuation requires World spatial mode."));
        if (R.Attenuation && !IsValid(R.Attenuation.Get()))
            return Reject(TEXT("InvalidSettings"), TEXT("Invalid attenuation asset."));
        const FSoftObjectPath Path = bHasId ? PathFor(R.SoundId) : R.SoftSource.ToSoftObjectPath();
        if (!bHasSource && !ValidSoftPath(Path))
            return Reject(TEXT("InvalidPath"), TEXT("Invalid asset path or DreamSFX sound ID."));
        const FString AssetPath = bHasSource ? R.Source->GetPathName() : Path.ToString();
        if (!R.Key.IsNone())
        {
            for (FVoice& Current : Voices)
            {
                if (!Current.Occupied() || Current.Owner.Get() != R.Owner.Get() || Current.Info.Key != R.Key) continue;
                if (!Current.Load.Stream && (!Current.Audio.IsValid() || !Current.Audio->IsActive()))
                {
                    Completed(Current);
                    break;
                }
                if (Current.Fading() || Current.Info.Mode != Mode || Current.Info.AssetPath != AssetPath)
                    return Reject(TEXT("KeyInUse"), TEXT("Owner/key already in use for another playback or fading out."));
                return Accept(Current.Info.Handle, TEXT("Existing"));
            }
        }
        if (Count >= Stats.VoiceBudget && Stats.VoiceBudget > 0)
        {
            // A component can finish before the service receives its next
            // tick. Do not reject a new sound on the strength of a stale count.
            for (auto& Current : Voices)
                if (Current.Occupied() && !Current.Load.Stream &&
                    (!Current.Audio.IsValid() || !Current.Audio->IsActive())) Completed(Current);
        }
        if (Count >= Stats.VoiceBudget)
        {
            ++Stats.BudgetRejected;
            return Reject(TEXT("VoiceBudget"), TEXT("No playback slot available."));
        }
        if (R.Values.Num() > 8)
            return Reject(TEXT("TooManyInputs"), TEXT("A DreamSFX graph accepts at most eight inputs."));
        int32 Index = Voices.IndexOfByPredicate([](const FVoice& V) { return !V.Occupied(); });
        if (Index == INDEX_NONE) Index = Voices.AddDefaulted();
        ++Count;
        FVoice& V = Voices[Index];
        V.Info.Handle = {WorldId, Index, ++NextGeneration};
        V.Info.SoundId = R.SoundId;
        V.Info.AssetPath = AssetPath;
        V.Info.Mode = Mode;
        V.Info.Key = R.Key;
        V.Info.GraphState = State;
        V.Info.Gain = R.Gain;
        V.Info.Pitch = R.Pitch;
        V.Info.Spatial = R.Spatial;
        V.Info.bUISound = R.bUISound;
        V.Info.Location = R.Location;
        if (R.Owner) V.Info.OwnerPath = R.Owner->GetPathName();
        V.Owner = R.Owner.Get();
        V.bOwnerBeganPlay = Actor && Actor->HasActorBegunPlay();
        V.Attenuation.Reset(R.Attenuation.Get());
        V.CreatedAt = FPlatformTime::Seconds();
        V.FadeIn = R.FadeInSeconds;
        V.Pending = R.Values;

        USoundBase* Source = bHasSource ? R.Source.Get() : Cast<USoundBase>(Path.ResolveObject());
        FResult Result;
        if (IsValid(Source) && !Source->HasAnyFlags(RF_NeedLoad | RF_NeedPostLoad | RF_NeedPostLoadSubobjects))
            Result = Launch(V, Source);
        else if (bHasSource)
            Result = Reject(TEXT("LoadingSource"), TEXT("Use SoftSource for a source still loading."), V.Info.Handle);
        else if (const FResult Shape = PendingInputs(R.Values, V.Info.Handle); !Shape.bAccepted) Result = Shape;
        else if (V.Load.Begin(Path, R.SoundId, V.CreatedAt + R.TimeoutSeconds))
        {
            Record(V, EState::Loading, TEXT("Loading"));
            Result = Accept(V.Info.Handle, TEXT("Loading"));
        }
        else Result = Reject(TEXT("LoadFailed"), TEXT("Failed to request an asynchronous load."), V.Info.Handle);
        if (!Result.bAccepted) End(V, EState::Failed, Result.Code, Result.Message);
        return Result;
    }

    void Completed(FVoice& V)
    {
        if (!V.Audio.IsValid()) End(V, EState::Failed, TEXT("ComponentLost"));
        else if (V.Fading()) End(V, EState::Stopped, TEXT("Stopped"));
        else if (V.bSawFinished) End(V, EState::Ended, TEXT("EngineFinished"));
        else End(V, EState::Failed, TEXT("StartUnconfirmed"), TEXT("Component became inactive without a UE finish notification."));
    }

    FResult Update(FVoice& V, TConstArrayView<FDreamSFXValue> Values, FName State, TConstArrayView<FName> Clear)
    {
        const auto H = V.Info.Handle;
        if (!State.IsNone() && V.Info.Mode != EMode::Live)
            return Reject(TEXT("NotLive"), TEXT("Only a live playback accepts state changes."), H);
        if (V.Load.Stream)
        {
            // No graph schema yet. Do not hide state transitions, clears or bad
            // input names behind last-write-wins. Resolve them after the load.
            if (!State.IsNone() || !Clear.IsEmpty())
                return Reject(TEXT("LoadPending"), TEXT("Retry state changes or clears after the load."), H);
            if (const FResult Shape = PendingInputs(Values, H); !Shape.bAccepted) return Shape;
            TArray<FDreamSFXValue> Next = V.Pending;
            Merge(Next, Values, {});
            if (Next.Num() > 8) return Reject(TEXT("TooManyInputs"), TEXT("Too many pending inputs."), H);
            V.Pending = MoveTemp(Next);
            return Accept(H, TEXT("Queued"));
        }
        UAudioComponent* Audio = V.Audio.Get();
        FResult R;
        R.Handle = H;
        if (V.Info.bWavePlayer)
        {
            const auto* Player = WavePlayerOf(Audio->GetSound());
            if (!Player) return Reject(TEXT("MissingPlayer"), TEXT("Wave Player no longer available."), H);
            if (!ApplyWave(Audio, *Player, Values, Clear, V.Info.Mode == EMode::Loop, false, R)) return R;
        }
        else if (!Apply(Audio, GraphOf(Audio->GetSound()), Values, State, Clear, R.Message, &R)) return R;
        SaveReceipt(V, R, State, Clear);
        R.Code = TEXT("Submitted");
        R.bAccepted = true;
        return R;
    }

    FVoice* Writable(FDreamSFXHandle Handle)
    {
        check(IsInGameThread());
        FVoice* V = Find(Handle);
        if (!V || V->Fading()) return nullptr;
        if (V->OwnerExpired(System.GetWorld()))
        {
            End(*V, EState::Stopped, TEXT("OwnerEnded"));
            return nullptr;
        }
        if (!V->Load.Stream && (!V->Audio.IsValid() || !V->Audio->IsActive()))
        {
            Completed(*V);
            return nullptr;
        }
        return V;
    }

    FResult Stop(FDreamSFXHandle Handle, float Seconds)
    {
        check(IsInGameThread());
        if (!NonNegative(Seconds)) return Reject(TEXT("InvalidFade"), TEXT("Fade must be finite and non-negative."), Handle);
        FVoice* V = Find(Handle);
        if (!V)
            return Recent(Handle) ? Accept(Handle, TEXT("AlreadyEnded"))
                : Reject(TEXT("StaleHandle"), TEXT("Unknown or expired playback."), Handle);
        if (V->Load.Stream)
        {
            End(*V, EState::Cancelled, TEXT("Cancelled"));
            return Accept(Handle, TEXT("Cancelled"));
        }
        UAudioComponent* Audio = V->Audio.Get();
        if (!Audio || !Audio->IsActive())
        {
            Completed(*V);
            return Accept(Handle, TEXT("AlreadyEnded"));
        }
        if (Seconds > 0.f && Audio->GetPlayState() != EAudioComponentPlayState::Paused)
        {
            if (!V->Fading())
            {
                V->FadeDeadline = V->FadeTime(*System.GetWorld()) + Seconds + 1.;
                Audio->FadeOut(Seconds, 0.f);
                Record(*V, EState::FadingOut, TEXT("StopRequested"));
            }
            return Accept(Handle, TEXT("StopRequested"));
        }
        End(*V, EState::Stopped, TEXT("Stopped"));
        return Accept(Handle, TEXT("Stopped"));
    }

    EPreload Preload(const FSoftObjectPath& Path, FName Id = NAME_None)
    {
        check(IsInGameThread());
        if (bClosed || !ValidSoftPath(Path)) return EPreload::Failed;
        FLoad* Found = Preloads.Find(Path);
        if (!Found)
        {
            if (Preloads.Num() >= PreloadLimit) return EPreload::Failed;
            FLoad Load;
            if (!Load.Begin(Path, Id, FPlatformTime::Seconds() + 30.)) return EPreload::Failed;
            Found = &Preloads.Add(Path, MoveTemp(Load));
        }
        return Found->Warm();
    }

    bool Release(const FSoftObjectPath& Path)
    {
        check(IsInGameThread());
        FLoad Load;
        if (!Preloads.RemoveAndCopyValue(Path, Load)) return false;
        Load.Release();
        return true;
    }

    void Tick()
    {
        const double Now = FPlatformTime::Seconds();
        UWorld* World = System.GetWorld();
        Drain();
        for (auto& Entry : Preloads) Entry.Value.Warm();
        for (FVoice& V : Voices)
        {
            if (!V.Occupied()) continue;
            if (V.OwnerExpired(World))
            {
                End(V, EState::Stopped, TEXT("OwnerEnded"));
                continue;
            }
            if (V.Load.Stream)
            {
                USoundBase* Asset = nullptr;
                if (Now >= V.Load.Deadline) End(V, EState::Failed, TEXT("LoadTimeout"));
                else if (const EPreload Loaded = V.Load.Poll(Asset); Loaded == EPreload::Ready)
                {
                    const FResult Result = Launch(V, Asset);
                    if (!Result.bAccepted) End(V, EState::Failed, Result.Code, Result.Message);
                }
                else if (Loaded == EPreload::Failed)
                    End(V, EState::Failed, TEXT("LoadFailed"), TEXT("Unable to resolve the requested sound. Check the ID and cook references."));
                continue;
            }
            UAudioComponent* Audio = V.Audio.Get();
            if (!Audio || !Audio->IsActive()) Completed(V);
            else if (!World->GetAudioDeviceRaw()) End(V, EState::Failed, TEXT("AudioDeviceLost"));
            else if (V.Fading() && V.FadeTime(*World) > V.FadeDeadline) End(V, EState::Stopped, TEXT("FadeTimeout"));
            else
            {
                const EState State = ComponentState(*Audio);
                if (State != V.Info.State) Record(V, State, TEXT("StateChanged"));
                if (Audio->IsVirtualized() != V.Info.bVirtualized)
                {
                    V.Info.bVirtualized = Audio->IsVirtualized();
                    Record(V, State, V.Info.bVirtualized ? TEXT("Virtualized") : TEXT("Realized"));
                }
            }
        }
    }

    void Close()
    {
        bClosed = true;
        for (FVoice& V : Voices)
            if (V.Occupied()) End(V, EState::Stopped, TEXT("WorldEnded"));
        for (auto& Entry : Preloads) Entry.Value.Release();
        Preloads.Reset();
        for (UAudioComponent* Audio : System.Components)
            if (IsValid(Audio)) Audio->DestroyComponent();
        System.Components.Reset();
        Idle.Reset();
        Draining.Reset();
    }
};

namespace DreamSFX::Playback
{
    static FResult Closed()
    {
        return Reject(TEXT("WorldClosed"), TEXT("Playback service is unavailable."));
    }

    static FResult Stale(FDreamSFXHandle Handle)
    {
        return Reject(TEXT("StaleHandle"), TEXT("No writable playback for this handle."), Handle);
    }
}

bool UDreamSFXPlaybackSubsystem::DoesSupportWorldType(EWorldType::Type Type) const
{
    return Type == EWorldType::Game || Type == EWorldType::PIE;
}

void UDreamSFXPlaybackSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
    Super::Initialize(Collection);
    Store = MakeShared<FDreamSFXPlaybackStore>(*this);
}

void UDreamSFXPlaybackSubsystem::OnWorldEndPlay(UWorld& InWorld)
{
    if (Store) Store->Close();
    Super::OnWorldEndPlay(InWorld);
}

void UDreamSFXPlaybackSubsystem::Deinitialize()
{
    if (Store) Store->Close();
    Store.Reset();
    Super::Deinitialize();
}

bool UDreamSFXPlaybackSubsystem::IsTickable() const
{
    return Store && !Store->bClosed && (Store->Count > 0 || !Store->Draining.IsEmpty() || !Store->Preloads.IsEmpty());
}

TStatId UDreamSFXPlaybackSubsystem::GetStatId() const
{
    RETURN_QUICK_DECLARE_CYCLE_STAT(UDreamSFXPlaybackSubsystem, STATGROUP_Tickables);
}

void UDreamSFXPlaybackSubsystem::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);
    if (Store && !Store->bClosed) Store->Tick();
}

FResult UDreamSFXPlaybackSubsystem::PlayOneShot(const FDreamSFXPlayRequest& R)
{
    return Store ? Store->Begin(R, EMode::OneShot, NAME_None) : Closed();
}

FResult UDreamSFXPlaybackSubsystem::StartLive(const FDreamSFXPlayRequest& R, FName State)
{
    return Store ? Store->Begin(R, EMode::Live, State) : Closed();
}

FResult UDreamSFXPlaybackSubsystem::StartLoop(const FDreamSFXPlayRequest& R)
{
    return Store ? Store->Begin(R, EMode::Loop, NAME_None) : Closed();
}

FResult UDreamSFXPlaybackSubsystem::UpdateWithClear(FDreamSFXHandle Handle, const TArray<FDreamSFXValue>& Values,
    FName State, const TArray<FName>& Clear)
{
    FVoice* V = Store ? Store->Writable(Handle) : nullptr;
    return V ? Store->Update(*V, Values, State, Clear) : Stale(Handle);
}

FResult UDreamSFXPlaybackSubsystem::Stop(FDreamSFXHandle Handle, float FadeOutSeconds)
{
    return Store ? Store->Stop(Handle, FadeOutSeconds) : Closed();
}

FResult UDreamSFXPlaybackSubsystem::SetPaused(FDreamSFXHandle Handle, bool bPause)
{
    FVoice* V = Store ? Store->Writable(Handle) : nullptr;
    if (!V) return Stale(Handle);
    if (!V->Audio.IsValid()) return Reject(TEXT("LoadPending"), TEXT("Pause after loading."), Handle);
    V->Audio->SetPaused(bPause);
    const EState State = ComponentState(*V->Audio.Get());
    if (State != V->Info.State) Store->Record(*V, State, bPause ? TEXT("Paused") : TEXT("Resumed"));
    return Accept(Handle);
}

FResult UDreamSFXPlaybackSubsystem::SetGain(FDreamSFXHandle Handle, float Gain)
{
    FVoice* V = Store ? Store->Writable(Handle) : nullptr;
    if (!V) return Stale(Handle);
    if (!NonNegative(Gain)) return Reject(TEXT("InvalidGain"), TEXT("Gain must be finite and non-negative."), Handle);
    V->Info.Gain = Gain;
    if (V->Audio.IsValid()) V->Audio->SetVolumeMultiplier(Gain);
    return Accept(Handle);
}

FResult UDreamSFXPlaybackSubsystem::SetPitch(FDreamSFXHandle Handle, float Pitch)
{
    FVoice* V = Store ? Store->Writable(Handle) : nullptr;
    if (!V) return Stale(Handle);
    if (!Positive(Pitch)) return Reject(TEXT("InvalidPitch"), TEXT("Pitch must be finite and positive."), Handle);
    V->Info.Pitch = Pitch;
    if (V->Audio.IsValid()) V->Audio->SetPitchMultiplier(Pitch);
    return Accept(Handle);
}

FResult UDreamSFXPlaybackSubsystem::SetLocation(FDreamSFXHandle Handle, FVector Location)
{
    FVoice* V = Store ? Store->Writable(Handle) : nullptr;
    if (!V) return Stale(Handle);
    if (V->Info.Spatial != EDreamSFXSpatialMode::World || Location.ContainsNaN())
        return Reject(TEXT("InvalidLocation"), TEXT("Supply a finite location on a world-space playback."), Handle);
    V->Info.Location = Location;
    if (V->Audio.IsValid()) V->Audio->SetWorldLocation(Location);
    return Accept(Handle);
}

UAudioComponent* UDreamSFXPlaybackSubsystem::GetComponent(FDreamSFXHandle Handle) const
{
    const FVoice* V = Store ? Store->Find(Handle) : nullptr;
    return V ? V->Audio.Get() : nullptr;
}

FDreamSFXPlaybackInfo UDreamSFXPlaybackSubsystem::Inspect(FDreamSFXHandle Handle) const
{
    if (Store)
    {
        if (const FVoice* V = Store->Find(Handle)) return V->Snapshot();
        if (const auto* Recent = Store->Recent(Handle)) return *Recent;
    }
    FDreamSFXPlaybackInfo Unknown;
    Unknown.Handle = Handle;
    Unknown.Code = TEXT("StaleHandle");
    return Unknown;
}

TArray<FDreamSFXPlaybackInfo> UDreamSFXPlaybackSubsystem::ListPlaybacks(bool bIncludeRecent) const
{
    TArray<FDreamSFXPlaybackInfo> Out;
    if (Store)
    {
        Out.Reserve(Store->Count + (bIncludeRecent ? Store->History.Num() : 0));
        for (const FVoice& V : Store->Voices) if (V.Occupied()) Out.Add(V.Snapshot());
        if (bIncludeRecent) Out.Append(Store->History);
    }
    return Out;
}

TArray<FDreamSFXPlaybackEvent> UDreamSFXPlaybackSubsystem::GetEventsSince(int64 AfterSequence) const
{
    TArray<FDreamSFXPlaybackEvent> Out;
    if (Store)
    {
        const int64 Last = Store->Stats.LastSequence;
        const int64 Start = FMath::Clamp(AfterSequence, Last - Store->Events.Num(), Last);
        Out.Reserve(int32(Last - Start));
        for (int64 I = Start; I < Last; ++I) Out.Add(Store->Events[I % EventLimit]);
    }
    return Out;
}

FDreamSFXPlaybackStats UDreamSFXPlaybackSubsystem::GetStats() const
{
    if (!Store) return {};
    auto Out = Store->Stats;
    Out.Idle = Store->Idle.Num();
    Out.Draining = Store->Draining.Num();
    Out.Registered = Components.Num();
    Out.Preloads = Store->Preloads.Num();
    for (const FVoice& V : Store->Voices)
    {
        if (!V.Occupied()) continue;
        if (V.Load.Stream) ++Out.Loading;
        if (const auto* Audio = V.Audio.Get(); Audio && Audio->IsActive())
        {
            ++Out.Active;
            Out.FadingOut += V.Fading();
            Out.Paused += Audio->GetPlayState() == EAudioComponentPlayState::Paused;
            Out.Virtualized += Audio->IsVirtualized();
        }
    }
    return Out;
}

bool UDreamSFXPlaybackSubsystem::SetBudgets(int32 MaxVoices, int32 MaxIdle)
{
    if (!Store || Store->bClosed || MaxVoices < 0 || MaxVoices > BudgetLimit || MaxIdle < 0 || MaxIdle > BudgetLimit)
        return false;
    Store->Stats.VoiceBudget = MaxVoices;
    Store->Stats.IdleBudget = MaxIdle;
    while (Store->Idle.Num() + Store->Draining.Num() > MaxIdle)
    {
        auto& Pool = Store->Draining.IsEmpty() ? Store->Idle : Store->Draining;
        Store->Discard(Pool.Pop(EAllowShrinking::No).Get());
    }
    return true;
}

EPreload UDreamSFXPlaybackSubsystem::Preload(FName SoundId)
{
    return Store ? Store->Preload(PathFor(SoundId), SoundId) : EPreload::Failed;
}

bool UDreamSFXPlaybackSubsystem::ReleasePreload(FName SoundId)
{
    return Store && Store->Release(PathFor(SoundId));
}

EPreload UDreamSFXPlaybackSubsystem::PreloadAsset(TSoftObjectPtr<USoundBase> SoftSource)
{
    return Store ? Store->Preload(SoftSource.ToSoftObjectPath()) : EPreload::Failed;
}

bool UDreamSFXPlaybackSubsystem::ReleasePreloadedAsset(TSoftObjectPtr<USoundBase> SoftSource)
{
    return Store && Store->Release(SoftSource.ToSoftObjectPath());
}
