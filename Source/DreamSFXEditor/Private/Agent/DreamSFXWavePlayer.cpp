#include "Agent/DreamSFXWaveAssets.h"
#include "DreamSFXWavePlayerData.h"
#include "MetasoundBuilderSubsystem.h"
#include "MetasoundBuilderBase.h"
#include "MetasoundGlobals.h"
#include "MetasoundSource.h"
#include "NodeTemplates/MetasoundFrontendNodeTemplateInput.h"
#include "Sound/SoundWave.h"
#include "UObject/Package.h"

namespace DreamSFX::Agent
{
    UMetaSoundSource* MakeWavePlayer(USoundWave& Wave, UPackage* Package, FName Name, float Cutoff, FString& Error)
    {
        check(IsInGameThread());
        auto Fail = [&](const TCHAR* Message) -> UMetaSoundSource* { Error = Message; return nullptr; };
        auto* Subsystem = UMetaSoundBuilderSubsystem::Get();
        if (!Subsystem) return Fail(TEXT("MetaSound builder unavailable."));

        EMetaSoundBuilderResult Status;
        auto Ok = [&]() { return Status == EMetaSoundBuilderResult::Succeeded; };
        FMetaSoundBuilderNodeOutputHandle Play;
        FMetaSoundBuilderNodeInputHandle Finished;
        TArray<FMetaSoundBuilderNodeInputHandle> Audio;
        auto* Builder = Subsystem->CreateSourceBuilder(NAME_None, Play, Finished, Audio, Status, EMetaSoundOutputAudioFormat::Stereo, true);
        if (!Builder || !Ok() || Audio.Num() != 2) return Fail(TEXT("Cannot create a stereo source builder."));

        const auto Player = Builder->AddNodeByClassName({TEXT("UE"), TEXT("Wave Player"), TEXT("Stereo")}, Status, 1);
        if (!Ok()) return Fail(TEXT("UE Wave Player (Stereo) v1 is unavailable."));
        auto Wire = [&](const FMetaSoundBuilderNodeOutputHandle& Out, const FMetaSoundBuilderNodeInputHandle& In)
        {
            Builder->ConnectNodes(Out, In, Status);
            return Ok();
        };
        auto Input = [&](const auto& Source, const auto& Node, FName Pin)
        {
            const auto Target = Builder->FindNodeInputByName(Node, Pin, Status);
            return Ok() && Wire(Source, Target);
        };
        if (!Input(Play, Player, TEXT("Play"))) return Fail(TEXT("Cannot wire the wave trigger."));
        const auto End = Builder->FindNodeOutputByName(Player, TEXT("On Finished"), Status);
        if (!Ok()) return Fail(TEXT("Cannot find the finished trigger."));
        // UE 5.8's Wave Player reports On Finished on the last sample. A source
        // generator zeroes audio starting AT the finish trigger. Forward it one
        // source frame later so a nonzero final sample survives (including a block edge).
        const auto Delay = Builder->AddNodeByClassName({TEXT("UE"), TEXT("Trigger Delay"), NAME_None}, Status, 1);
        if (!Ok() || !Input(End, Delay, TEXT("In"))) return Fail(TEXT("Cannot wire the end-of-wave delay."));
        const auto Time = Builder->FindNodeInputByName(Delay, TEXT("Delay Time"), Status);
        if (!Ok()) return Fail(TEXT("Cannot find the end-of-wave delay time."));
        const float DelaySeconds = 1.f / FMath::Clamp(float(Wave.GetImportedSampleRate()), 8000.f, 48000.f);
        Builder->SetNodeInputDefault(Time, FMetasoundFrontendLiteral(DelaySeconds), Status);
        if (!Ok()) return Fail(TEXT("Cannot set the end-of-wave delay."));
        const auto Done = Builder->FindNodeOutputByName(Delay, TEXT("Out"), Status);
        if (!Ok() || !Wire(Done, Finished)) return Fail(TEXT("Cannot wire the finished trigger."));

        auto Expose = [&](FName Control, FName Pin, const FMetasoundFrontendLiteral& Value)
        {
            const auto Target = Builder->FindNodeInputByName(Player, Pin, Status);
            if (!Ok()) return false;
            FName ActualName, Type;
            Builder->GetNodeInputData(Target, ActualName, Type, Status);
            if (!Ok()) return false;
            const auto Source = Builder->AddGraphInputNode(Control, Type, Value, Status);
            return Ok() && Wire(Source, Target);
        };
        if (!Expose(TEXT("Wave"), TEXT("Wave Asset"), Subsystem->CreateObjectMetaSoundLiteral(&Wave)) ||
            !Expose(TEXT("PitchSemitones"), TEXT("Pitch Shift"), FMetasoundFrontendLiteral(0.f)) ||
            !Expose(TEXT("StartSeconds"), TEXT("Start Time"), FMetasoundFrontendLiteral(0.f)) ||
            !Expose(TEXT("Loop"), TEXT("Loop"), FMetasoundFrontendLiteral(false)) ||
            !Expose(TEXT("LoopStartSeconds"), TEXT("Loop Start"), FMetasoundFrontendLiteral(0.f)) ||
            !Expose(TEXT("LoopDurationSeconds"), TEXT("Loop Duration"), FMetasoundFrontendLiteral(-1.f)))
            return Fail(TEXT("Cannot expose a native Wave Player control."));

        FMetaSoundBuilderNodeOutputHandle Frequency;
        if (Cutoff > 0.f)
        {
            FName Type;
            const auto Default = Subsystem->CreateFloatMetaSoundLiteral(Cutoff, Type);
            Frequency = Builder->AddGraphInputNode(TEXT("LowpassHz"), Type, Default, Status);
            if (!Ok()) return Fail(TEXT("Cannot expose low-pass cutoff."));
        }
        for (int32 Channel = 0; Channel < 2; ++Channel)
        {
            auto Signal = Builder->FindNodeOutputByName(Player, Channel ? TEXT("Out Right") : TEXT("Out Left"), Status);
            if (!Ok()) return Fail(TEXT("Cannot find wave output."));
            if (Cutoff > 0.f)
            {
                const auto Filter = Builder->AddNodeByClassName({TEXT("UE"), TEXT("One-Pole Low Pass Filter"), TEXT("Audio")}, Status, 1);
                if (!Ok() || !Input(Signal, Filter, TEXT("In")) || !Input(Frequency, Filter, TEXT("Cutoff Frequency")))
                    return Fail(TEXT("Cannot wire low-pass filters."));
                Signal = Builder->FindNodeOutputByName(Filter, TEXT("Out"), Status);
                if (!Ok()) return Fail(TEXT("Cannot find the filtered output."));
            }
            if (!Wire(Signal, Audio[Channel])) return Fail(TEXT("Cannot connect wave output."));
        }

        const bool bPersist = Package != GetTransientPackage();
        auto* Source = NewObject<UMetaSoundSource>(Package, Name, bPersist ? RF_Public | RF_Standalone : RF_Transient);
        auto* Data = NewObject<UDreamSFXWavePlayerData>(Source);
        Data->LowpassHz = Cutoff;
        Source->AddAssetUserData(Data);
        TScriptInterface<IMetaSoundDocumentInterface> Interface;
        Interface.SetObject(Source);
        Interface.SetInterface(Cast<IMetaSoundDocumentInterface>(Source));
        FMetaSoundFrontendDocumentBuilder Target(Interface);
        Target.InitDocument(&Builder->GetConstBuilder().GetConstDocumentChecked(), nullptr, false);
        if (bPersist)
        {
            Target.InitNodeLocations();
            Metasound::Frontend::FInputNodeTemplate::GetChecked().Inject(Target, true);
        }
        Source->ConformObjectToDocument();
        Source->RebuildReferencedAssetClasses();
        Target.FinishBuilding();
        if (Metasound::CanEverExecuteGraph()) Source->UpdateAndRegisterForExecution(Metasound::Frontend::FMetaSoundAssetRegistrationOptions{});
        return Source;
    }
}
