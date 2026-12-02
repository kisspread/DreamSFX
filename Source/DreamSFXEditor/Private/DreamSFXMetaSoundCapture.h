#pragma once

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Sound/SoundGenerator.h"

namespace DreamSFX::V2
{
    class FStereoMetaSoundCapture
    {
    public:
        explicit FStereoMetaSoundCapture(ISoundGenerator& InGenerator)
            : Generator(InGenerator)
        {
            const int32 Samples = Generator.GetDesiredNumSamplesToRenderPerCallback();
            if (Samples > 0 && Samples % 2 == 0 && Generator.GetNumChannels() == 2)
                Block.SetNumUninitialized(Samples);
        }

        int32 GetBlockFrames() const { return Block.Num() / 2; }

        TConstArrayView<float> Read()
        {
            // Match the Audio Mixer: read complete generator blocks. Partial pulls
            // can reorder leftover samples in stock UE 5.8's MetaSound generator.
            Generator.GetNextBuffer(Block.GetData(), Block.Num(), true);
            return Block;
        }

    private:
        ISoundGenerator& Generator;
        TArray<float> Block;
    };
}
#endif
