#include "Agent/DreamSFXAgent.h"
#include "Agent/DreamSFXAgentInternal.h"
#include "DreamSFXSafePaths.h"
#include "MCP/DreamSFXMCP.h"
#include "Editor.h"
#include "Async/Async.h"
#include "Modules/ModuleManager.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/PackageName.h"
#include "Serialization/JsonSerializer.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "UObject/Package.h"

namespace DreamSFX::Agent
{
    FString ProjectRelative(const FString& File)
    {
        FString Relative = FPaths::ConvertRelativePathToFull(File);
        const FString Root = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
        if (!FPaths::IsUnderDirectory(Relative, Root) || !FPaths::MakePathRelativeTo(Relative, *Root)) return {};
        FPaths::NormalizeFilename(Relative);
        return Relative;
    }

    FString UniqueOutputDirectory()
    {
        const FString Out = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("DreamMCP/artifacts/sfx") / FGuid::NewGuid().ToString(EGuidFormats::Digits));
        return IsLocalPath(Out, FPaths::ProjectDir()) ? Out : FString();
    }

    bool SafeName(const FString& Text)
    {
        if (Text.IsEmpty() || Text == TEXT("none") || Text.Len() > 96 || Text.StartsWith(TEXT(".")) || Text.EndsWith(TEXT(".")) || Text.Contains(TEXT(".."))) return false;
        for (const TCHAR C : Text)
            if (!(C >= 'a' && C <= 'z') && !(C >= '0' && C <= '9') && C != '.' && C != '-' && C != '_') return false;
        FString Stem = Text;
        int32 Dot;
        if (Stem.FindChar('.', Dot)) Stem.LeftInline(Dot);
        return Stem != TEXT("con") && Stem != TEXT("nul") && Stem != TEXT("aux") && Stem != TEXT("prn")
            && !(Stem.Len() == 4 && (Stem.StartsWith(TEXT("com")) || Stem.StartsWith(TEXT("lpt"))) && FChar::IsDigit(Stem[3]));
    }

    bool ProjectInputPath(const FString& Name, const FString& Prefix, const FString& Extension, FString& Full)
    {
        if (!Name.StartsWith(Prefix + TEXT("/"), ESearchCase::CaseSensitive) || !Name.EndsWith(Extension) ||
            Name.Len() > 320 || Name.Contains(TEXT("..")) || Name.Contains(TEXT("\\")) ||
            Name.Contains(TEXT(":")) || Name.Contains(TEXT("//"))) return false;
        Full = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
        TArray<FString> Parts;
        Name.ParseIntoArray(Parts, TEXT("/"));
        for (const FString& Part : Parts)
        {
            Full /= Part;
            if (Part.IsEmpty() || Part.TrimStartAndEnd() != Part || Part.EndsWith(TEXT(".")) ||
                FPlatformFileManager::Get().GetPlatformFile().IsSymlink(*Full) == ESymlinkResult::Symlink) return false;
        }
        return IsLocalPath(Full, FPaths::ProjectDir() / Prefix);
    }

    FString ClipMessage(const FString& Message)
    {
        FString Out = Message;
        const auto Plugin = IPluginManager::Get().FindPlugin(TEXT("DreamSFX"));
        if (Plugin)
            Out.ReplaceInline(*FPaths::ConvertRelativePathToFull(Plugin->GetBaseDir()), TEXT("DreamSFX"));
        Out.ReplaceInline(*FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()), TEXT(""));
        return Out.TrimStartAndEnd().Left(1500);
    }

    bool AssetAvailableForWrite(const FString& PackageName, FString& Error)
    {
        if (!PackageName.StartsWith(TEXT("/Game/DreamSFX/")) || !FPackageName::IsValidLongPackageName(PackageName))
        {
            Error = TEXT("Expected a generated DreamSFX package.");
            return false;
        }
        const FString File = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
        if (!IsLocalPath(File, FPaths::ProjectDir()))
        {
            Error = TEXT("Refusing to write through a linked asset path.");
            return false;
        }
        UPackage* Package = FindPackage(nullptr, *PackageName);
        if (!Package) return true;
        if (Package->IsDirty()) { Error = TEXT("The target package has unsaved changes."); return false; }
        UObject* Asset = FindObject<UObject>(Package, *FPackageName::GetLongPackageAssetName(PackageName));
        UAssetEditorSubsystem* Editors = GEditor ? GEditor->GetEditorSubsystem<UAssetEditorSubsystem>() : nullptr;
        if (Asset && Editors && Editors->FindEditorForAsset(Asset, false))
        {
            Error = TEXT("Close the target asset editor before updating the generated asset.");
            return false;
        }
        return true;
    }

    bool SaveJson(const FObject& Object, const FString& Path)
    {
        FString Json;
        return FJsonSerializer::Serialize(Object, TJsonWriterFactory<>::Create(&Json))
            && IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true)
            && FFileHelper::SaveStringToFile(Json, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
    }

    void FAgentReply::Issue(const FString& Code, const FString& Message, const FString& File, int32 Line, int32 Column, const FString& Hint)
    {
        auto Row = MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("code"), Code);
        Row->SetStringField(TEXT("severity"), TEXT("error"));
        Row->SetStringField(TEXT("message"), ClipMessage(Message));
        if (!File.IsEmpty()) Row->SetStringField(TEXT("file"), File);
        if (Line > 0) Row->SetNumberField(TEXT("line"), Line);
        if (Column > 0) Row->SetNumberField(TEXT("column"), Column);
        if (!Hint.IsEmpty()) Row->SetStringField(TEXT("hint"), Hint);
        Add(Diagnostics, Row);
    }

    void FAgentReply::Fail(const FString& Code, const FString& Message, const FString& Type)
    {
        bOk = false;
        Outcome = Type;
        Reason = Code;
        Summary = ClipMessage(Message);
        if (Diagnostics.IsEmpty()) Issue(Code, Message);
    }

    void FAgentReply::Written(const FString& Path, const FString& State)
    {
        auto Row = MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("asset"), Path);
        Row->SetStringField(TEXT("state"), State);
        Add(Writes, Row);
    }

    void FAgentReply::Artifact(const FString& FullPath, const FString& Kind, const FString& Title)
    {
        const FString Relative = ProjectRelative(FullPath);
        if (!Relative.StartsWith(TEXT("Saved/DreamMCP/artifacts/")) || !FPaths::FileExists(FullPath)) return;
        auto Row = MakeShared<FJsonObject>();
        Row->SetStringField(TEXT("path"), Relative);
        Row->SetStringField(TEXT("kind"), Kind);
        Row->SetStringField(TEXT("title"), Title);
        Add(Artifacts, Row);
    }

    FObject FAgentReply::ToJson() const
    {
        auto Result = MakeShared<FJsonObject>();
        Result->SetBoolField(TEXT("ok"), bOk);
        Result->SetStringField(TEXT("outcome"), Outcome);
        if (!Reason.IsEmpty()) Result->SetStringField(TEXT("reason"), Reason);
        else Result->SetField(TEXT("reason"), MakeShared<FJsonValueNull>());
        Result->SetStringField(TEXT("summary"), Summary.Replace(TEXT("\n"), TEXT(" ")).Replace(TEXT("\r"), TEXT(" ")));
        if (!Text.IsEmpty()) Result->SetStringField(TEXT("text"), Text);
        Result->SetArrayField(TEXT("diagnostics"), Diagnostics);
        Result->SetArrayField(TEXT("writes"), Writes);
        Result->SetArrayField(TEXT("artifacts"), Artifacts);
        Result->SetArrayField(TEXT("next"), Next);
        Result->SetObjectField(TEXT("data"), Data);
        return Result;
    }

    static bool LoadScenario(FObject& Args, FString& Error)
    {
        const bool bPreset = Args->HasField(TEXT("preset"));
        if (!bPreset && !Args->HasField(TEXT("scenario"))) return true;
        if (bPreset && Args->HasField(TEXT("scenario"))) { Error = TEXT("Choose either preset or scenario."); return false; }
        FString File;
        if (bPreset)
        {
            const FString Name = String(Args, TEXT("preset"));
            if (!SafeName(Name)) { Error = TEXT("Expected a bundled scenario name without its extension."); return false; }
            File = FPaths::GetPath(LibraryRoot(TEXT("factory"))) / TEXT("Scenarios") / (Name + TEXT(".json"));
        }
        else
        {
            const FString Name = String(Args, TEXT("scenario"));
            if (!ProjectInputPath(Name, TEXT("DSFX"), TEXT(".json"), File))
            {
                Error = TEXT("Use a project-relative DSFX/...json file without links.");
                return false;
            }
        }

        TSharedPtr<FJsonObject> Content;
        FString Body;
        const int64 Size = IFileManager::Get().FileSize(*File);
        if (Size <= 0 || Size > (1 << 20) || !FFileHelper::LoadFileToString(Body, *File) ||
            !FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Body), Content) || !Content)
        {
            Error = TEXT("Scenario JSON missing, malformed, or larger than 1 MiB.");
            return false;
        }
        if (Content->HasField(TEXT("scenario")) || Content->HasField(TEXT("preset")))
        {
            Error = TEXT("A scenario cannot include another scenario.");
            return false;
        }
        if (Content->HasField(TEXT("sound")))
        {
            if (!Content->HasTypedField<EJson::String>(TEXT("sound")) || Content->HasField(TEXT("id")))
            {
                Error = TEXT("Provide one sound ID in the scenario.");
                return false;
            }
            Content->SetStringField(TEXT("id"), Content->GetStringField(TEXT("sound")));
            Content->RemoveField(TEXT("sound"));
        }
        for (const auto& Pair : Args->Values)
        {
            const FString Key(*Pair.Key);
            if (Key == TEXT("scenario") || Key == TEXT("preset")) continue;
            if ((Key == TEXT("id") || Key == TEXT("library")) && Content->HasField(Key) &&
                Content->GetStringField(Key) != Pair.Value->AsString())
            {
                Error = TEXT("Scenario and request disagree about the sound or library.");
                return false;
            }
            Content->SetField(Key, Pair.Value);
        }
        Args = Content.ToSharedRef();
        return true;
    }

    TFuture<FObject> TryRenderAsync(const FString& Action, const FObject& Request, const TSharedRef<FRenderProgress>& Progress)
    {
        check(IsInGameThread());
        if (Action != TEXT("render") && Action != TEXT("verify")) return {};
        FObject Args = Request;
        FString Error;
        if (!MCP::Validate(Action, Args, Error) ||
            (Action == TEXT("verify") && (!LoadScenario(Args, Error) || !MCP::Validate(Action, Args, Error))) ||
            String(Args, TEXT("backend"), TEXT("core")) != TEXT("core")) return {};

        // Resolve immutable, source-only inputs on the game thread. Any lookup or
        // compile error goes through the normal diagnostic path. No UObjects are
        // passed to the worker. Load the optional encoder before entering the pool.
        const FString Id = String(Args, TEXT("id"));
        const FString Library = String(Args, TEXT("library"), TEXT("project"));
        auto Files = MakeShared<FDreamSFXLibrarySnapshot, ESPMode::ThreadSafe>();
        TArray<FDreamSFXSourceDiagnostic> Issues;
        Files->Load(LibraryRoot(Library), &Issues);
        FDreamSFXSoundDocument Doc;
        if (!Doc.LoadFromSnapshot(Files, Id, Error)) return {};
        if (!FModuleManager::Get().LoadModule(TEXT("ImageWrapper"))) return {};
        return Async(EAsyncExecution::ThreadPool, [Action, Args, Doc = MoveTemp(Doc), Progress]()
        {
            FAgentReply Out;
            ProcessAudio(Action, Args, Doc, Out, &Progress.Get());
            return Out.ToJson();
        });
    }

    FObject Execute(const FString& Action, const FObject& Request)
    {
        check(IsInGameThread());
        FAgentReply Reply;
        FString Error;
        FObject Args = Request;
        if (!MCP::Validate(Action, Args, Error) ||
            (Action == TEXT("verify") && (!LoadScenario(Args, Error) || !MCP::Validate(Action, Args, Error))))
            Reply.Fail(TEXT("DSFX300"), Error);
        else if (Action == TEXT("find")) Search(Args, Reply);
        else if (Action == TEXT("inspect")) InspectWorld(Args, Reply);
        else if (Action == TEXT("capture")) CaptureWorld(Args, Reply);
        else if (Action == TEXT("wrap")) WrapWave(Args, Reply);
        else if (Action == TEXT("compose")) Compose(Args, Reply);
        else if (Action == TEXT("import")) ImportWave(Args, Reply);
        else ProcessLibrary(Action, Args, Reply);
        return Reply.ToJson();
    }
}
