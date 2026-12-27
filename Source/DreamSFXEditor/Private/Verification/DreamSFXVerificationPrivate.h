#pragma once

#include "DreamSFXVerification.h"
#include "Dom/JsonObject.h"

namespace DreamSFX::Agent::Verification
{
    using FObject = TSharedRef<FJsonObject>;
    using FArray = TArray<TSharedPtr<FJsonValue>>;

    constexpr int32 MaxDurationMs = 150000; // Compiler preview limit plus maximum release tail.
    constexpr int32 MaxWindows = 512;
    constexpr int32 MaxChanges = 4096;
    constexpr int32 MaxExpect = 128;
    constexpr int32 MaxRate = 96000;
    constexpr int32 MinRate = 8000;
    constexpr float Silence = 1.e-5f; // Same as DreamSFXGraphAssets.
    constexpr double FloorDb = -180.;
    constexpr double Pcm16Tolerance = 1.6 / 32768.;

    inline bool Fail(FObject Result, const TCHAR* Code, FString& Error, FString Message)
    {
        Error = MoveTemp(Message);
        Result->SetBoolField(TEXT("ok"), false);
        Result->SetStringField(TEXT("code"), Code);
        Result->SetStringField(TEXT("message"), Error);
        return false;
    }

    struct FStep
    {
        double Ms = 0.;
        int32 Frame = 0;
        FName State;
        // Index into the immutable graph input table. Unset clears an override.
        TMap<int32, TOptional<float>> Values;
        bool bStop = false;
    };

    struct FWindow
    {
        int32 Begin = 0;
        int32 End = 0;
        FObject Expected = MakeShared<FJsonObject>();
    };

    struct FScenario
    {
        int32 Rate = 48000;
        FString Backend = TEXT("core");
        bool bLive = false;
        bool bExplicitDuration = false;
        int32 FrameLimit = 0;
        int32 WindowFrames = 0;
        FStep Initial;
        FStep Compare;
        TArray<FStep> Changes;
        TArray<FWindow> Checks;
        TMap<FName, int32> ExpectedStarts;
    };

    bool Parse(const V2::FGraphPtr& Graph, const FJsonObject& Request, FScenario& Plan, FString& Error);
    bool ParseAnalysis(const FJsonObject& Request, FScenario& Plan, FString& Error);
    bool Analyze(TConstArrayView<float> Stereo, const FScenario& Plan, FObject Result, FString& Error);
    FObject CompareSignals(TConstArrayView<float> A, TConstArrayView<float> B);
}
