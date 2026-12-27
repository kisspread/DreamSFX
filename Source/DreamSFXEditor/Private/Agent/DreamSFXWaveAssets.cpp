#include "Agent/DreamSFXWaveAssets.h"
#include "Agent/DreamSFXAssetTarget.h"
#include "Audio.h"
#include "DreamSFXGraphAsset.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/FileHelper.h"
#include "Memory/SharedBuffer.h"
#include "MetasoundSource.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Sound/SoundWave.h"
#include "UObject/MetaData.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

namespace DreamSFX::Agent
{
    // Ownership lives in editor-only package metadata. Refuse to adopt unrelated assets.
    namespace Waves
    {
        constexpr const TCHAR* OwnerKey = TEXT("DreamSFX.Source");
        constexpr const TCHAR* ContentKey = TEXT("DreamSFX.PCM");
        constexpr const TCHAR* PlayerKey = TEXT("DreamSFX.Player");

        FString Encode(const FString& Name)
        {
            FString Encoded = FPackageName::GetLongPackageAssetName(V2::GraphPackageName(FName(*Name)));
            return Encoded.RightChop(3);
        }

        FString Hash(const uint8* Bytes, int32 Count, int32 Rate)
        {
            return FString::FromInt(Rate) + TEXT("_") + FMD5::HashBytes(Bytes, Count);
        }

        bool CheckVariant(const FObject& Args, FAgentReply& Out)
        {
            if (!Args->HasField(TEXT("variant"))) return true;
            const FString Variant = String(Args, TEXT("variant"));
            if (SafeName(Variant) && Variant.Len() <= 40) return true;
            Out.Fail(TEXT("DSFX310"), TEXT("Use a short lower-case variant name, up to 40 characters."));
            return false;
        }

        struct FPlayerPlan
        {
            FGeneratedTarget Target;
            FString Version;
            float Cutoff = 0.f;

            bool Prepare(const FObject& Args, const FString& WavePath, FAgentReply& Out)
            {
                const FString Variant = String(Args, TEXT("variant"));
                Cutoff = float(Number(Args, TEXT("lowpassHz"), 0.));
                Version = FString::Printf(TEXT("v3|%s|%.9g|%s"), *WavePath, Cutoff, *Variant);
                const FString AssetName = FPackageName::ObjectPathToObjectName(WavePath);
                const FString Package = TEXT("/Game/DreamSFX/Players/MSW_") + AssetName.Left(64) + TEXT("_")
                    + FMD5::HashAnsiString(*Version).Left(12);
                if (!Target.Prepare(Package, Out)) return false;
                if (Target.Existing && (!Target.Existing->IsA<UMetaSoundSource>() ||
                    Target.Package->GetMetaData().GetValue(Target.Existing, PlayerKey) != Version))
                {
                    Out.Fail(TEXT("DSFX313"), TEXT("Another asset occupies the player path. Choose another variant."));
                    return false;
                }
                return true;
            }

            void Save(USoundWave& Wave, FAgentReply& Out) const
            {
                auto* Source = Cast<UMetaSoundSource>(Target.Existing);
                if (!Source)
                {
                    FString Error;
                    Source = MakeWavePlayer(Wave, Target.Package, Target.Name, Cutoff, Error);
                    if (!Source) { Out.Fail(TEXT("DSFX314"), Error, TEXT("engine-error")); return; }
                    Target.Package->GetMetaData().SetValue(Source, PlayerKey, *Version);
                    if (!Target.Save(Source, Out)) return;
                }
                auto Controls = MakeShared<FJsonObject>();
                Controls->SetStringField(TEXT("Wave"), Wave.GetPathName());
                Controls->SetBoolField(TEXT("Loop"), false);
                for (const auto* Key : {TEXT("PitchSemitones"), TEXT("StartSeconds"), TEXT("LoopStartSeconds")})
                    Controls->SetNumberField(Key, 0.);
                Controls->SetNumberField(TEXT("LoopDurationSeconds"), -1.);
                if (Cutoff > 0.f) Controls->SetNumberField(TEXT("LowpassHz"), Cutoff);
                Out.Data->SetObjectField(TEXT("generatedDefaults"), Controls);
                Out.Data->SetStringField(TEXT("playerPath"), Source->GetPathName());
                Out.Data->SetStringField(TEXT("playerStatus"), Target.Existing ? TEXT("reused") : TEXT("created"));
                Out.Summary += Target.Existing ? TEXT(" Reused the existing player without rewiring it.") : TEXT(" Created an editable stereo MetaSound Wave Player.");
            }
        };

        void FillWave(USoundWave& Wave, TConstArrayView<uint8> PCM, int32 Rate, bool bExisting, int32 Channels = 2)
        {
            TArray<uint8> Wav;
            SerializeWaveFile(Wav, PCM.GetData(), PCM.Num(), Channels, Rate);
            Wave.RawData.UpdatePayload(FSharedBuffer::Clone(Wav.GetData(), Wav.Num()));
            Wave.SetImportedSampleRate(Rate);
            Wave.SetSampleRate(Rate);
            Wave.NumChannels = Channels;
            Wave.TotalSamples = PCM.Num() / (Channels * sizeof(int16));
            Wave.Duration = float(Wave.TotalSamples) / Rate;
            if (!bExisting)
            {
                Wave.bLooping = false;
                // In UE 5.8, passing false keeps ProjectDefined on a new asset.
                Wave.SetSoundAssetCompressionType(ESoundAssetCompressionType::PCM, true);
            }
            Wave.InvalidateCompressedData(bExisting);
            Wave.FinishCachePlatformData();
        }
    }

    USoundWave* ResolveWave(const FString& Path, FAgentReply& Out)
    {
        if (!Path.StartsWith(TEXT("/Game/")) || Path.Len() > 512 || Path.Contains(TEXT(":")) ||
            !FPackageName::IsValidObjectPath(Path) || !FPackageName::DoesPackageExist(FPackageName::ObjectPathToPackageName(Path)))
        {
            Out.Fail(TEXT("DSFX315"), TEXT("Use the object path of an existing project SoundWave, for example /Game/Audio/SW_Rain.SW_Rain."));
            return nullptr;
        }
        auto* Wave = LoadObject<USoundWave>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
        if (!Wave || Wave->GetClass() != USoundWave::StaticClass() || !Wave->GetPathName().StartsWith(TEXT("/Game/")) ||
            Wave->NumChannels < 1 || Wave->Duration <= 0.f || !FMath::IsFinite(Wave->Duration))
        {
            Out.Fail(TEXT("DSFX316"), TEXT("Expected a finite imported or baked SoundWave. MetaSound and procedural objects cannot be wrapped."));
            return nullptr;
        }
        if (Wave->GetPackage()->IsDirty())
        {
            Out.Fail(TEXT("DSFX306"), TEXT("Save the source SoundWave first."));
            return nullptr;
        }
        Out.Data->SetStringField(TEXT("wavePath"), Wave->GetPathName());
        Out.Data->SetNumberField(TEXT("waveSeconds"), Wave->Duration);
        Out.Data->SetNumberField(TEXT("waveChannels"), Wave->NumChannels);
        return Wave;
    }

    // FWaveModInfo can repair a truncated data chunk in place. Check the original
    // RIFF layout first, before the import parser changes any length fields.
    static bool CompleteRiff(TConstArrayView<uint8> Bytes)
    {
        const auto Read32 = [&](int32 I) -> uint32
        {
            return uint32(Bytes[I]) | (uint32(Bytes[I + 1]) << 8) | (uint32(Bytes[I + 2]) << 16) | (uint32(Bytes[I + 3]) << 24);
        };
        if (Bytes.Num() < 44 || Read32(4) != uint32(Bytes.Num() - 8) ||
            FMemory::Memcmp(Bytes.GetData(), "RIFF", 4) || FMemory::Memcmp(Bytes.GetData() + 8, "WAVE", 4)) return false;
        bool bFormat = false, bData = false;
        for (int32 I = 12; I < Bytes.Num();)
        {
            if (Bytes.Num() - I < 8) return false;
            const uint32 Length = Read32(I + 4);
            if (Length > uint32(Bytes.Num() - I - 8)) return false;
            if (!FMemory::Memcmp(Bytes.GetData() + I, "fmt ", 4))
            {
                if (bFormat || Length < 16) return false;
                bFormat = true;
            }
            else if (!FMemory::Memcmp(Bytes.GetData() + I, "data", 4))
            {
                if (bData || !bFormat || Length == 0 || (Length & 1)) return false;
                bData = true;
            }
            I += 8 + int32(Length + (Length & 1u));
            if (I > Bytes.Num()) return false;
        }
        return bFormat && bData;
    }

    void ImportWave(const FObject& Args, FAgentReply& Out)
    {
        using namespace Waves;
        const FString Name = String(Args, TEXT("name"));
        const FString File = String(Args, TEXT("file"));
        FString Full;
        if (!SafeName(Name) || !ProjectInputPath(File, TEXT("DSFX/Waves"), TEXT(".wav"), Full))
        {
            Out.Fail(TEXT("DSFX324"), TEXT("Provide a lower-case asset ID and a regular DSFX/Waves/...wav file without links."));
            return;
        }
        TArray<uint8> FileData;
        TUniquePtr<FArchive> Input(IFileManager::Get().CreateFileReader(*Full, FILEREAD_Silent));
        if (Input && Input->TotalSize() >= 44 && Input->TotalSize() <= (32 << 20))
        {
            FileData.SetNumUninitialized(int32(Input->TotalSize()));
            Input->Serialize(FileData.GetData(), FileData.Num());
        }
        if (!Input || Input->IsError() || !CompleteRiff(FileData))
        {
            Out.Fail(TEXT("DSFX325"), TEXT("Expected a readable RIFF WAV up to 32 MiB."));
            return;
        }
        FWaveModInfo Info;
        if (!Info.ReadWaveInfo(FileData.GetData(), FileData.Num()) || *Info.pFormatTag != 1 ||
            *Info.pBitsPerSample != 16 || (*Info.pChannels != 1 && *Info.pChannels != 2) ||
            *Info.pSamplesPerSec < 8000 || *Info.pSamplesPerSec > 96000 ||
            *Info.pBlockAlign != *Info.pChannels * 2 || *Info.pAvgBytesPerSec != *Info.pSamplesPerSec * *Info.pBlockAlign ||
            !Info.SampleDataSize ||
            Info.SampleDataSize % *Info.pBlockAlign != 0 || Info.SampleDataSize != *Info.pWaveDataSize ||
            Info.SampleDataStart < FileData.GetData() || Info.SampleDataEnd > FileData.GetData() + FileData.Num())
        {
            Out.Fail(TEXT("DSFX325"), TEXT("Use uncompressed PCM16 mono or stereo WAV at 8–96 kHz."), TEXT("source-error"));
            return;
        }
        const int32 Rate = int32(*Info.pSamplesPerSec);
        const int32 Channels = int32(*Info.pChannels);
        const FString Signature = Hash(Info.SampleDataStart, Info.SampleDataSize, Rate);
        const FString Owner = TEXT("wav:") + File;
        FGeneratedTarget Target;
        if (!Target.Prepare(TEXT("/Game/DreamSFX/Imported/SW_") + Encode(Name), Out)) return;
        FPlayerPlan Player;
        if (Flag(Args, TEXT("player")) && !Player.Prepare(Args, Target.Path + TEXT(".") + Target.Name.ToString(), Out)) return;
        auto* Wave = Cast<USoundWave>(Target.Existing);
        auto& Meta = Target.Package->GetMetaData();
        if (Target.Existing)
        {
            TArray<uint8> Old;
            uint32 OldRate = 0;
            uint16 OldChannels = 0;
            if (!Wave || Meta.GetValue(Wave, OwnerKey) != Owner || Meta.GetValue(Wave, ContentKey) != Signature ||
                !Wave->GetImportedSoundWaveData(Old, OldRate, OldChannels) || OldChannels != Channels ||
                Hash(Old.GetData(), Old.Num(), OldRate) != Signature)
            {
                Out.Fail(TEXT("DSFX326"), TEXT("A different recording already uses this ID. Use a new name; existing imports are never replaced."));
                return;
            }
        }
        else
        {
            Wave = NewObject<USoundWave>(Target.Package, Target.Name, RF_Public | RF_Standalone);
            FillWave(*Wave, TConstArrayView<uint8>(Info.SampleDataStart, Info.SampleDataSize), Rate, false, Channels);
            Meta.SetValue(Wave, OwnerKey, *Owner);
            Meta.SetValue(Wave, ContentKey, *Signature);
            if (!Target.Save(Wave, Out)) return;
        }
        Out.Data->SetStringField(TEXT("file"), File);
        Out.Data->SetStringField(TEXT("wavePath"), Wave->GetPathName());
        Out.Data->SetStringField(TEXT("waveStatus"), Target.Existing ? TEXT("unchanged") : TEXT("created"));
        Out.Data->SetStringField(TEXT("pcmRevision"), Signature);
        Out.Data->SetNumberField(TEXT("sampleRate"), Rate);
        Out.Data->SetNumberField(TEXT("channels"), Channels);
        Out.Data->SetNumberField(TEXT("frames"), Info.SampleDataSize / *Info.pBlockAlign);
        Out.Summary = Target.Existing ? TEXT("Recording unchanged.") : TEXT("Imported PCM into a SoundWave. Original WAV untouched.");
        if (Flag(Args, TEXT("player"))) Player.Save(*Wave, Out);
    }

    void WrapWave(const FObject& Args, FAgentReply& Out)
    {
        if (!Waves::CheckVariant(Args, Out)) return;
        auto* Wave = ResolveWave(String(Args, TEXT("wave")), Out);
        if (!Wave) return;
        Out.Summary = TEXT("Preserved the original SoundWave.");
        Waves::FPlayerPlan Player;
        if (Player.Prepare(Args, Wave->GetPathName(), Out)) Player.Save(*Wave, Out);
    }

    void BakeWave(const FObject& Args, const FDreamSFXSoundDocument& Doc, TConstArrayView<float> Samples, int32 Rate, FAgentReply& Out)
    {
        using namespace Waves;
        if (!CheckVariant(Args, Out)) return;
        if (Samples.IsEmpty() || Samples.Num() % 2 || Rate < 8000 || Rate > 96000)
        {
            Out.Fail(TEXT("DSFX317"), TEXT("Expected finite stereo audio at 8-96 kHz."));
            return;
        }
        TArray<int16> PCM;
        PCM.Reserve(Samples.Num());
        for (float Value : Samples)
        {
            if (!FMath::IsFinite(Value) || FMath::Abs(Value) > 1.f)
            {
                Out.Fail(TEXT("DSFX233"), TEXT("Fix over-range samples in the source before baking."), TEXT("source-error"));
                return;
            }
            PCM.Add(int16(FMath::RoundToInt(Value * (Value < 0.f ? 32768.f : 32767.f))));
        }
        const TConstArrayView<uint8> Bytes(reinterpret_cast<const uint8*>(PCM.GetData()), PCM.Num() * sizeof(int16));
        const FString Signature = Hash(Bytes.GetData(), Bytes.Num(), Rate);
        const FString Variant = String(Args, TEXT("variant"));
        const FString Owner = String(Args, TEXT("library"), TEXT("project")) + TEXT(":") + Doc.Id() + TEXT(":") + Variant;
        const FString Path = TEXT("/Game/DreamSFX/Baked/SW_") + Encode(Doc.Id()) + (Variant.IsEmpty() ? FString() : TEXT("_v") + Encode(Variant));
        FGeneratedTarget Target;
        if (!Target.Prepare(Path, Out)) return;
        FPlayerPlan Player;
        if (Flag(Args, TEXT("player")) && !Player.Prepare(Args, Target.Path + TEXT(".") + Target.Name.ToString(), Out)) return;
        auto* Wave = Cast<USoundWave>(Target.Existing);
        auto& Meta = Target.Package->GetMetaData();
        TArray<uint8> Old;
        uint32 OldRate = 0;
        uint16 Channels = 0;
        FString Previous;
        if (Target.Existing)
        {
            if (!Wave || Wave->GetClass() != USoundWave::StaticClass() || Meta.GetValue(Wave, OwnerKey) != Owner ||
                !Wave->GetImportedSoundWaveData(Old, OldRate, Channels) || Channels != 2 ||
                (Previous = Hash(Old.GetData(), Old.Num(), OldRate)) != Meta.GetValue(Wave, ContentKey))
            {
                Out.Fail(TEXT("DSFX318"), TEXT("A different asset or an edited recording occupies this path. Choose a new variant."));
                return;
            }
        }
        const bool bChanged = Previous != Signature;
        if (bChanged)
        {
            if (Target.Existing && (IFileManager::Get().IsReadOnly(*Target.File) || Wave->IsGeneratingAudio()))
            {
                Out.Fail(TEXT("DSFX319"), TEXT("The target is read-only or currently in use."));
                return;
            }
            if (!Wave) Wave = NewObject<USoundWave>(Target.Package, Target.Name, RF_Public | RF_Standalone);
            FillWave(*Wave, Bytes, Rate, Target.Existing != nullptr);
            Meta.SetValue(Wave, OwnerKey, *Owner);
            Meta.SetValue(Wave, ContentKey, *Signature);
            if (!Target.Save(Wave, Out))
            {
                if (Target.Existing)
                {
                    FillWave(*Wave, Old, OldRate, true);
                    Meta.SetValue(Wave, ContentKey, *Previous);
                }
                return;
            }
        }
        Out.Data->SetStringField(TEXT("wavePath"), Wave->GetPathName());
        Out.Data->SetStringField(TEXT("waveStatus"), !bChanged ? TEXT("unchanged") : Target.Existing ? TEXT("saved") : TEXT("created"));
        Out.Data->SetNumberField(TEXT("pcmBytes"), Bytes.Num());
        Out.Data->SetStringField(TEXT("pcmRevision"), Signature);
        Out.Data->SetStringField(TEXT("codec"), Wave->GetRuntimeFormat().ToString());
        Out.Summary = bChanged ? TEXT("Baked a finite stereo SoundWave.") : TEXT("Baked PCM unchanged.");
        Add(Out.Next, FString(TEXT("This freezes the authored performance. Keep the procedural source for dynamic inputs or state changes.")));
        if (Flag(Args, TEXT("player"))) Player.Save(*Wave, Out);
    }
}
