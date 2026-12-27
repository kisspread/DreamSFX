#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Async/Future.h"

namespace DreamSFX::Agent
{
    /** Local commandlet and DreamMCP share exactly one implementation. Call on the game thread. */
    TSharedRef<FJsonObject> Execute(const FString& Action, const TSharedRef<FJsonObject>& Args);
    struct FRenderProgress
    {
        TAtomic<bool> bCancel{false};
        TAtomic<int32> Percent{0};

        // One decision for the whole render, including both passes of a comparison. Once the
        // worker has claimed the files, a late cancel cannot hide a successful or failed save.
        bool RequestCancel()
        {
            EDecision Expected = EDecision::Pending;
            if (!Decision.CompareExchange(Expected, EDecision::Cancel))
                return Expected == EDecision::Cancel;
            bCancel.Store(true);
            return true;
        }

        bool TryBeginCommit()
        {
            EDecision Expected = EDecision::Pending;
            return !bCancel.Load() && Decision.CompareExchange(Expected, EDecision::Commit);
        }

    private:
        enum class EDecision : uint8 { Pending, Cancel, Commit };
        TAtomic<EDecision> Decision{EDecision::Pending};
    };

    /** Only pure Core rendering is eligible. An invalid future leaves execution to the game thread. */
    TFuture<TSharedRef<FJsonObject>> TryRenderAsync(const FString& Action, const TSharedRef<FJsonObject>& Args,
        const TSharedRef<FRenderProgress>& Progress);
    void Shutdown();
}
