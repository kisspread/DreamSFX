#include "DreamSFXCue.h"
#include "Components/AudioComponent.h"
#include "DreamSFXCueInternal.h"
#include "Engine/AssetManager.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "MetasoundSource.h"

namespace DreamSFX::Cue
{
    static FDreamSFXCueResult ErrorResult(FName Code, FString Message, int32 Voices = 0)
    {
        FDreamSFXCueResult Result;
        Result.Code = Code;
        Result.Message = MoveTemp(Message);
        Result.Voices = Voices;
        return Result;
    }

    struct FLease
    {
        FDreamSFXCueVoice Voice;
        int32 Index = INDEX_NONE;
        float Gain = 1.f;
        float Pitch = 1.f;
        bool bPending = false;
        bool bNewTrigger = false;
    };
}

struct FDreamSFXCueSession
{
    using FLease = DreamSFX::Cue::FLease;

    TWeakObjectPtr<UDreamSFXPlaybackSubsystem> Player;
    TArray<FDreamSFXCueLayer> Layers;
    TArray<FDreamSFXValue> Macros;
    TArray<uint32> Ordinals;
    TArray<FLease> Leases;
    FVector Location = FVector::ZeroVector;
    FName Medium;
    int32 Seed = 0;
    int32 Budget = 0;
    int32 LastCapacity = 0;
    bool bUISound = false;
    bool bWantsContinuous = false;

    bool Matches(const FDreamSFXCueLayer& L) const
    {
        return L.Medium.IsNone() || L.Medium == Medium;
    }

    int32 Capacity(int32 Own) const
    {
        const auto Stats = Player->GetStats();
        const int32 Others = FMath::Max(0, Stats.Active + Stats.Loading - Own);
        return FMath::Clamp(Stats.VoiceBudget - Others, 0, Budget);
    }

    bool NeedsRefresh(FVector NewLocation)
    {
        if (!Player.IsValid()) return true;
        if (Capacity(Leases.Num()) != LastCapacity) return true;
        const bool bMoved = !Location.Equals(NewLocation);
        for (const auto& Slot : Leases)
        {
            const auto H = Slot.Voice.Handle;
            const UAudioComponent* Audio = Player->GetComponent(H);
            if (Slot.bPending)
            {
                if (Audio || Player->Inspect(H).State != EDreamSFXPlaybackState::Loading) return true;
            }
            else if (!Audio || !Audio->IsActive()) return true;
            if (bMoved && Layers[Slot.Index].Spatial == EDreamSFXSpatialMode::World &&
                !Player->SetLocation(H, NewLocation).bAccepted) return true;
        }
        Location = NewLocation;
        return false;
    }

    FDreamSFXPlaybackResult Play(FLease& Slot)
    {
        const auto& Layer = Layers[Slot.Index];
        FDreamSFXPlayRequest R;
        R.Owner = Owner;
        R.SoftSource = Layer.Variants[Slot.Voice.Variant];
        R.Spatial = Layer.Spatial;
        R.Location = Location;
        R.FadeInSeconds = Layer.FadeInSeconds;
        R.bUISound = bUISound;
        DreamSFX::Cue::Map(Layer, Macros, R, true);
        Slot.Gain = R.Gain;
        Slot.Pitch = R.Pitch;
        if (Layer.Mode == EDreamSFXPlaybackMode::Live) return Player->StartLive(R, Layer.State);
        if (Layer.Mode == EDreamSFXPlaybackMode::Loop) return Player->StartLoop(R);
        return Player->PlayOneShot(R);
    }

    FDreamSFXPlaybackResult Apply(FLease& Slot)
    {
        FDreamSFXPlayRequest R;
        DreamSFX::Cue::Map(Layers[Slot.Index], Macros, R, false);
        FDreamSFXPlaybackResult Result;
        Result.bAccepted = true;
        if (!R.Values.IsEmpty()) Result = Player->Update(Slot.Voice.Handle, R.Values);
        if (!Result.bAccepted || !Result.Clamped.IsEmpty()) return Result;
        if (R.Gain != Slot.Gain)
        {
            Result = Player->SetGain(Slot.Voice.Handle, R.Gain);
            if (!Result.bAccepted) return Result;
            Slot.Gain = R.Gain;
        }
        if (R.Pitch != Slot.Pitch)
        {
            Result = Player->SetPitch(Slot.Voice.Handle, R.Pitch);
            Slot.Pitch = R.Pitch;
        }
        return Result;
    }

    UDreamSFXCueComponent* Owner = nullptr;
};

UDreamSFXCueComponent::UDreamSFXCueComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.bStartWithTickEnabled = false;
    PrimaryComponentTick.bTickEvenWhenPaused = true;
}

FDreamSFXCueResult UDreamSFXCueComponent::Start(UDreamSFXCue* Cue, const TArray<FDreamSFXValue>& MacroInputs,
    FName Medium, int32 Seed, int32 Budget)
{
    using namespace DreamSFX::Cue;
    const int32 OldCount = Session ? Session->Leases.Num() : 0;
    auto* Player = IsRegistered() && GetWorld() ? GetWorld()->GetSubsystem<UDreamSFXPlaybackSubsystem>() : nullptr;
    if (!Player) return LastResult = ErrorResult(TEXT("MissingWorld"), TEXT("Register the cue component in a game world."), OldCount);
    if (Budget < 0 || Budget > 32) return LastResult = ErrorResult(TEXT("InvalidBudget"), TEXT("Budget must be 0..32."), OldCount);
    FString Error;
    if (!IsValid(Cue) || !Cue->Validate(Error))
        return LastResult = ErrorResult(TEXT("InvalidCue"), Error.IsEmpty() ? TEXT("Missing cue.") : Error, OldCount);
    TArray<FDreamSFXValue> Initial = Cue->Macros;
    if (!SetMacros(Initial, MacroInputs, Error)) return LastResult = ErrorResult(TEXT("InvalidMacro"), Error, OldCount);

    Stop();
    CurrentCue = Cue;
    Session = MakeShared<FDreamSFXCueSession>();
    Session->Owner = this;
    Session->Player = Player;
    Session->Layers = Cue->Layers; // Editing the asset never rebinds a running slot.
    Session->Macros = MoveTemp(Initial);
    Session->Ordinals.SetNumZeroed(Cue->Layers.Num());
    Session->Medium = Medium;
    Session->Seed = Seed;
    Session->Budget = Budget;
    Session->bUISound = bUISound;
    return Reconcile(NAME_None, false);
}

FDreamSFXCueResult UDreamSFXCueComponent::Update(const TArray<FDreamSFXValue>& MacroInputs, FName Medium, int32 Budget)
{
    using namespace DreamSFX::Cue;
    if (!Session) return LastResult = ErrorResult(TEXT("NotStarted"), TEXT("Start the cue before updating."));
    if (Budget < 0 || Budget > 32)
        return LastResult = ErrorResult(TEXT("InvalidBudget"), TEXT("Budget must be 0..32."), Session->Leases.Num());
    FString Error;
    if (!SetMacros(Session->Macros, MacroInputs, Error))
        return LastResult = ErrorResult(TEXT("InvalidMacro"), Error, Session->Leases.Num());
    Session->Medium = Medium;
    Session->Budget = Budget;
    return Reconcile(NAME_None, !MacroInputs.IsEmpty());
}

FDreamSFXCueResult UDreamSFXCueComponent::Trigger(FName Event)
{
    using namespace DreamSFX::Cue;
    if (!Session) return LastResult = ErrorResult(TEXT("NotStarted"), TEXT("Start the cue before triggering."));
    if (Event.IsNone() || !Session->Layers.ContainsByPredicate([&](const auto& L) { return L.Trigger == Event && Session->Matches(L); }))
        return LastResult = ErrorResult(TEXT("NoMatchingTrigger"), TEXT("No matching one-shot in this medium."), Session->Leases.Num());
    return Reconcile(Event, false);
}

FDreamSFXCueResult UDreamSFXCueComponent::Reconcile(FName Event, bool bUpdate)
{
    using namespace DreamSFX::Cue;
    using EMode = EDreamSFXPlaybackMode;
    auto& S = *Session;
    auto* Player = S.Player.Get();
    TArray<FLease> Plan;
    Plan.Reserve(S.Leases.Num() + S.Layers.Num());
    auto Abort = [&](FName Code, FString Reason)
    {
        if (Player)
            for (const auto& Item : Plan)
                if (Item.Voice.Handle.IsValid()) Player->Stop(Item.Voice.Handle);
        Stop();
        return LastResult = ErrorResult(Code, MoveTemp(Reason));
    };
    if (!Player) return Abort(TEXT("MissingWorld"), TEXT("Playback service unavailable."));

    S.Location = GetComponentLocation();
    for (auto& Existing : S.Leases)
    {
        const auto& Layer = S.Layers[Existing.Index];
        const auto H = Existing.Voice.Handle;
        if (!S.Matches(Layer) || (Layer.Mode != EMode::OneShot && Muted(Layer, S.Macros)))
        {
            Player->Stop(H);
            continue;
        }
        const UAudioComponent* Audio = Player->GetComponent(H);
        if (Existing.bPending || !Audio || !Audio->IsActive())
        {
            const auto Info = Player->Inspect(H);
            if (Info.State == EDreamSFXPlaybackState::Failed)
                return Abort(Info.Code, Layer.Name.ToString() + TEXT(" ") + Info.Message);
            if (Info.State != EDreamSFXPlaybackState::Loading && !Info.bActive)
            {
                if (Layer.Mode == EMode::OneShot) continue;
                return Abort(TEXT("UnexpectedEnd"), Layer.Name.ToString() + TEXT(" ended outside cue control."));
            }
            if (Existing.bPending && Audio)
            {
                FString Error;
                if (!ValidateSource(Layer, Layer.Variants[Existing.Voice.Variant].Get(), Error))
                    return Abort(TEXT("InvalidSource"), Error);
                if (!Info.LastClamped.IsEmpty()) return Abort(TEXT("InputClamped"), Layer.Name.ToString());
                Existing.bPending = false;
            }
        }
        if (Layer.Spatial == EDreamSFXSpatialMode::World)
            Player->SetLocation(H, S.Location);
        Existing.bNewTrigger = false;
        Plan.Add(Existing);
    }

    S.LastCapacity = S.Capacity(Plan.Num());
    S.bWantsContinuous = false;
    int32 AudibleTriggers = 0;
    for (int32 I = 0; I < S.Layers.Num(); ++I)
    {
        const auto& L = S.Layers[I];
        if (!S.Matches(L)) continue;
        const bool bHit = L.Mode == EMode::OneShot;
        if (bHit && L.Trigger != Event) continue;
        const uint32 Ordinal = bHit ? S.Ordinals[I]++ : 0u;
        if (Muted(L, S.Macros)) continue;
        if (bHit) ++AudibleTriggers;
        if (!bHit)
        {
            S.bWantsContinuous = true;
            if (Plan.ContainsByPredicate([I](const auto& Item) { return Item.Index == I; })) continue;
        }
        auto& New = Plan.AddDefaulted_GetRef();
        New.Index = I;
        New.Voice.Layer = L.Name;
        New.bNewTrigger = bHit;
        New.Voice.Variant = ChooseVariant(L, S.Seed, Ordinal);
    }

    Plan.StableSort([&](const auto& A, const auto& B)
    {
        const int32 PA = S.Layers[A.Index].Priority;
        const int32 PB = S.Layers[B.Index].Priority;
        return PA == PB ? A.Index < B.Index : PA > PB;
    });
    const int32 Kept = FMath::Min(S.LastCapacity, Plan.Num());
    const int32 Suppressed = Plan.Num() - Kept;
    for (int32 I = Kept; I < Plan.Num(); ++I)
        if (Plan[I].Voice.Handle.IsValid()) Player->Stop(Plan[I].Voice.Handle);
    Plan.SetNum(Kept, EAllowShrinking::No);

    int32 Triggered = 0;
    for (auto& Slot : Plan)
    {
        const auto& L = S.Layers[Slot.Index];
        FDreamSFXPlaybackResult Result;
        if (!Slot.Voice.Handle.IsValid())
        {
            Result = S.Play(Slot);
            Slot.Voice.Handle = Result.Handle;
            Slot.bPending = Result.Code == TEXT("Loading");
            Triggered += Slot.bNewTrigger;
        }
        else if (bUpdate && L.Mode != EMode::OneShot) Result = S.Apply(Slot);
        else continue;
        if (!Result.bAccepted) return Abort(Result.Code, L.Name.ToString() + TEXT(" ") + Result.Message);
        if (!Result.Clamped.IsEmpty()) return Abort(TEXT("InputClamped"), L.Name.ToString());
    }
    S.Leases = MoveTemp(Plan);
    RefreshTick();
    LastResult = {};
    LastResult.Voices = Kept;
    LastResult.Suppressed = Suppressed;
    LastResult.bAccepted = Event.IsNone() || Triggered > 0;
    LastResult.Code = !LastResult.bAccepted ? TEXT("VoiceBudget") : Suppressed ? TEXT("Degraded") : TEXT("Accepted");
    if (!LastResult.bAccepted)
    {
        if (AudibleTriggers == 0)
        {
            LastResult.Code = TEXT("Muted");
            LastResult.Message = TEXT("All matching one-shots have zero gain.");
        }
        else LastResult.Message = TEXT("No slot available for this event. It will not be queued.");
    }
    return LastResult;
}

void UDreamSFXCueComponent::Stop()
{
    if (Session)
    {
        if (auto* Player = Session->Player.Get())
            for (const auto& Slot : Session->Leases) Player->Stop(Slot.Voice.Handle);
        Session.Reset();
    }
    CurrentCue = nullptr;
    LastResult = {};
    LastResult.Code = TEXT("Stopped");
    LastResult.bAccepted = true;
    RefreshTick();
}

TArray<FDreamSFXCueVoice> UDreamSFXCueComponent::Inspect() const
{
    TArray<FDreamSFXCueVoice> Result;
    if (Session) for (const auto& Slot : Session->Leases) Result.Add(Slot.Voice);
    return Result;
}

EDreamSFXPreloadState UDreamSFXCueComponent::Preload(UDreamSFXCue* Cue)
{
    if (Cue && PreloadCue == Cue && Stream)
    {
        CheckPreload();
        return PreloadState;
    }
    ReleasePreload();
    if (!IsRegistered() || !IsValid(Cue) || !UAssetManager::IsInitialized() || !Cue->Validate(PreloadError))
    {
        if (PreloadError.IsEmpty()) PreloadError = TEXT("Register the component and supply a cue to preload.");
        return PreloadState = EDreamSFXPreloadState::Failed;
    }
    TArray<FSoftObjectPath> Paths;
    for (const auto& Layer : Cue->Layers)
        for (const auto& Source : Layer.Variants) Paths.AddUnique(Source.ToSoftObjectPath());
    // The manager shares actual package loads. Keep an independent lease so
    // releasing this emitter cannot free a caller's world-level preload.
    Stream = UAssetManager::GetStreamableManager().RequestAsyncLoad(Paths);
    PreloadCue = Cue;
    PreloadDeadline = FPlatformTime::Seconds() + 30.;
    PreloadState = EDreamSFXPreloadState::Loading;
    CheckPreload();
    RefreshTick();
    return PreloadState;
}

void UDreamSFXCueComponent::CheckPreload()
{
    if (PreloadState != EDreamSFXPreloadState::Loading) return;
    FString Error;
    if (!Stream || !Stream->IsActive() || Stream->HasError() || !IsValid(PreloadCue.Get()))
        Error = TEXT("Cue preload failed.");
    else if (!Stream->HasLoadCompleted())
    {
        if (FPlatformTime::Seconds() < PreloadDeadline) return;
        Error = TEXT("Cue preload timed out.");
    }
    else
    {
        for (const auto& L : PreloadCue->Layers)
            for (const auto& Source : L.Variants)
                if (!Source.IsValid()) Error = TEXT("Missing sound: ") + Source.ToString();
        if (Error.IsEmpty() && PreloadCue->Validate(Error))
        {
            for (const auto& L : PreloadCue->Layers)
                for (const auto& Source : L.Variants)
                    if (auto* Meta = Cast<UMetaSoundSource>(Source.Get()); Meta && !Meta->IsRegistered() && !IsRunningCookCommandlet())
                        Meta->InitResources();
            PreloadState = EDreamSFXPreloadState::Ready;
            RefreshTick();
            return;
        }
    }
    ReleasePreload();
    PreloadError = MoveTemp(Error);
    PreloadState = EDreamSFXPreloadState::Failed;
}

void UDreamSFXCueComponent::ReleasePreload()
{
    if (Stream)
    {
        if (Stream->IsLoadingInProgress()) Stream->CancelHandle();
        else if (Stream->IsActive()) Stream->ReleaseHandle();
        Stream.Reset();
    }
    PreloadCue = nullptr;
    PreloadState = EDreamSFXPreloadState::Unknown;
    PreloadError.Reset();
    RefreshTick();
}

void UDreamSFXCueComponent::RefreshTick()
{
    const bool bMonitor = Session && (!Session->Leases.IsEmpty() || (Session->bWantsContinuous && Session->Budget > 0));
    SetComponentTickEnabled(bMonitor || PreloadState == EDreamSFXPreloadState::Loading);
}

void UDreamSFXCueComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* TickFunction)
{
    Super::TickComponent(DeltaTime, TickType, TickFunction);
    CheckPreload();
    if (Session && Session->NeedsRefresh(GetComponentLocation())) Reconcile(NAME_None, false);
}

void UDreamSFXCueComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    Stop();
    ReleasePreload();
    Super::EndPlay(EndPlayReason);
}

void UDreamSFXCueComponent::OnUnregister()
{
    Stop();
    ReleasePreload();
    Super::OnUnregister();
}
