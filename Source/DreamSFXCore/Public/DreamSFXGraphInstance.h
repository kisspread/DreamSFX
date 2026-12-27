#pragma once

#include "DreamSFXGraphIR.h"

namespace DreamSFX::V2
{
    class DREAMSFXCORE_API FGraphInstance
    {
    public:
        FGraphInstance();
        ~FGraphInstance();

        bool Prepare(FGraphPtr Graph, int32 SampleRate, FString& Error);
        /** Control clock in Hz (0 for a graph without a control program). */
        static int32 GetControlRate(const FGraphPtr& Graph);
        static int32 GetQuantumFrames();
        /** Names accepted by GetVoiceStarts, in declaration order. No renderer is constructed. */
        static TArray<FName> GetVoiceBankNames(const FGraphPtr& Graph);
        /** Earliest quantum where the control program can read a new input, or INDEX_NONE. */
        int64 GetNextControlFrame() const;
        void Restart();
        bool SetInput(FName Name,double Value);
        void ClearInput(FName Name);
        bool SetState(FName State);
        uint32 GetVoiceStarts(FName Bank) const;
        /** Cumulative starts per control-program bank since Restart, not a concurrency count. */
        TMap<FName, uint32> GetVoiceStartCounts() const;
#if WITH_DEV_AUTOMATION_TESTS
        void ObserveProgram(TFunction<void(FName,double)> OnLaunch,
            TFunction<void(const FPortRef&,double,double,double)> OnTarget,
            TFunction<void(FName,int32,FName,int64,int64)> OnGate = {});
#endif
        // Writes stereo PCM, zeroing the portion after the last frame. Returns frames consumed.
        int32 Render(float* Stereo, int32 Frames);
        bool IsFinished() const;
        bool HasRenderError() const;
        /** First invalid output since Restart. Non-finite samples are still silenced for playback. */
        int64 GetFirstNonFiniteFrame() const;
        int64 GetLengthFrames() const;

    private:
        struct FImpl;
        TUniquePtr<FImpl> Impl;
    };
}
