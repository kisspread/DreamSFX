#pragma once

#include "AudioParameter.h"
#include "DreamSFXGraphIR.h"

class FJsonObject;
class UMetaSoundSource;

namespace DreamSFX::Agent
{
    struct FRenderProgress;

    /**
     * Render the compiled graph offline and verify a bounded input timeline.
     * Pass only scenario fields. A non-empty, caller-owned job directory enables WAV export.
     * Native MetaSound verification must run on the game thread. OutStereo contains the
     * primary interleaved float signal only on success. Failed assertions retain measurements.
     * For background Core jobs supply exclusive JSON values and optional atomic progress.
     */
    bool Verify(const V2::FGraphPtr& Graph, const TSharedRef<FJsonObject>& Request, const FString& OutputDir,
        TSharedRef<FJsonObject> Result, FString& Error, TArray<float>* OutStereo = nullptr,
        FRenderProgress* Progress = nullptr);

    /** Use the same expect/windowMs checks on a captured stereo signal without rendering a graph. */
    bool AnalyzeStereo(TConstArrayView<float> Stereo, int32 SampleRate, const TSharedRef<FJsonObject>& Request,
        TSharedRef<FJsonObject> Result, FString& Error);

    /** Pull at most Frames of a prepared stereo player using its own native block size.
     *  Optional end probe observes one further block without appending or timing it.
     *  The final block can include zero padding. Use AnalyzeStereo for signal assertions. */
    bool CapturePlayer(UMetaSoundSource* Source, int32 Rate, int32 Frames, TArray<float>& Stereo,
        TSharedRef<FJsonObject> Result, FString& Error, TArray<FAudioParameter> Inputs = {}, bool bCheckEnd = false);
}
