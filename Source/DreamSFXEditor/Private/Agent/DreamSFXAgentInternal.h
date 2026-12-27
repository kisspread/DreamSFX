#pragma once

#include "Agent/DreamSFXAgent.h"
#include "DreamSFXSoundDocument.h"

class UMetaSoundSource;
class USoundWave;

namespace DreamSFX::Agent
{
    using FObject = TSharedRef<FJsonObject>;
    using FArray = TArray<TSharedPtr<FJsonValue>>;

    inline FString String(const FObject& Object, const TCHAR* Key, const FString& Default = {})
    {
        FString Value;
        return Object->TryGetStringField(Key, Value) ? Value : Default;
    }

    inline bool Flag(const FObject& Object, const TCHAR* Key)
    {
        bool Value = false;
        return Object->TryGetBoolField(Key, Value) && Value;
    }

    inline double Number(const FObject& Object, const TCHAR* Key, double Default)
    {
        double Value;
        return Object->TryGetNumberField(Key, Value) ? Value : Default;
    }

    inline void Add(FArray& Array, const FObject& Item) { Array.Add(MakeShared<FJsonValueObject>(Item)); }
    inline void Add(FArray& Array, const FString& Item) { Array.Add(MakeShared<FJsonValueString>(Item)); }

    FString ProjectRelative(const FString& File);
    FString UniqueOutputDirectory();
    bool SafeName(const FString& Text);
    bool ProjectInputPath(const FString& Name, const FString& Prefix, const FString& Extension, FString& Full);

    FString ClipMessage(const FString& Message);
    bool AssetAvailableForWrite(const FString& PackageName, FString& Error);
    bool SaveJson(const FObject& Object, const FString& Path);

    struct FAgentReply
    {
        bool bOk = true;
        FString Outcome = TEXT("ok"), Reason, Summary, Text;
        FObject Data = MakeShared<FJsonObject>();
        FArray Diagnostics, Writes, Artifacts, Next;

        void Issue(const FString& Code, const FString& Message, const FString& File = {}, int32 Line = 0, int32 Column = 0, const FString& Hint = {});
        void Fail(const FString& Code, const FString& Message, const FString& Type = TEXT("refused"));
        void Written(const FString& Path, const FString& State);
        void Artifact(const FString& FullPath, const FString& Kind, const FString& Title);
        FObject ToJson() const;
    };

    FObject DescribeGraph(const FDreamSFXSoundDocument& Doc, const FString& Library);
    void AddGraphFacts(const FDreamSFXSoundDocument& Doc, const FObject& Value);
    void Search(const FObject& Args, FAgentReply& Out);
    FString LibraryRoot(const FString& Library);
    FString SourceName(const FString& Library, const FString& Path);
    void ProcessLibrary(const FString& Action, const FObject& Args, FAgentReply& Out);
    void ProcessAudio(const FString& Action, const FObject& Args, const FDreamSFXSoundDocument& Doc, FAgentReply& Out, FRenderProgress* Progress = nullptr);
    void Compose(const FObject& Args, FAgentReply& Out);
    void ImportWave(const FObject& Args, FAgentReply& Out);
    void WrapWave(const FObject& Args, FAgentReply& Out);
    void BakeWave(const FObject& Args, const FDreamSFXSoundDocument& Doc, TConstArrayView<float> Samples, int32 Rate, FAgentReply& Out);
    void ProfileWave(const FObject& Args, TConstArrayView<float> Reference, int32 Rate, FAgentReply& Out);
    void InspectWorld(const FObject& Args, FAgentReply& Out);
    void CaptureWorld(const FObject& Args, FAgentReply& Out);
}
