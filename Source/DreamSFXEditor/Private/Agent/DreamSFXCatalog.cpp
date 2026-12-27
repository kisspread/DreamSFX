#include "Agent/DreamSFXAgentInternal.h"
#include "DreamSFXGraphAsset.h"
#include "DreamSFXSafePaths.h"
#include "HAL/FileManager.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Sound/SoundWave.h"
#include "DreamSFXGraphInstance.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonSerializer.h"

namespace DreamSFX::Agent
{
    FString LibraryRoot(const FString& Library)
    {
        if (Library == TEXT("factory"))
        {
            const auto Plugin = IPluginManager::Get().FindPlugin(TEXT("DreamSFX"));
            return FPaths::ConvertRelativePathToFull(Plugin->GetBaseDir() / TEXT("Resources/Presets"));
        }
        return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("DSFX"));
    }

    FString SourceName(const FString& Library, const FString& Path)
    {
        if (Path.IsEmpty()) return {};
        if (Library != TEXT("factory")) return ProjectRelative(Path);
        FString Name = Path;
        if (!FPaths::MakePathRelativeTo(Name, *(LibraryRoot(Library) / TEXT("_")))) return TEXT("factory");
        return TEXT("factory/") + Name;
    }

    // Metadata is an authoring aid. It never changes the compiler, defaults, or Play behavior.
    static FObject ReadCatalog(const FString& Library)
    {
        const FString Path = Library == TEXT("factory")
            ? FPaths::GetPath(LibraryRoot(Library)) / TEXT("AgentCatalog.json")
            : LibraryRoot(Library) / TEXT("AgentCatalog.json");
        FString Body;
        TSharedPtr<FJsonObject> Object;
        if (IsLocalPath(Path, FPaths::GetPath(Path)) && FPaths::FileExists(Path) &&
            IFileManager::Get().FileSize(*Path) <= (1 << 20) && FFileHelper::LoadFileToString(Body, *Path) &&
            FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Body), Object) && Object)
            return Object.ToSharedRef();
        return MakeShared<FJsonObject>();
    }

    static FObject EffectiveCatalog(const FString& Library, const FDreamSFXLibrarySnapshot& Snapshot)
    {
        auto Result = ReadCatalog(Library);
        if (Library != TEXT("project")) return Result;
        // A project instance copies its factory definition verbatim. Inherit
        // defaults only while that definition is still identical.
        const auto Factory = ReadCatalog(TEXT("factory"));
        FDreamSFXLibrarySnapshot Presets;
        bool bScanned = false;
        for (const auto& Entry : Snapshot.Entries)
        {
            if (!Entry.ParentId.IsEmpty() || Result->HasField(Entry.Id) || !Factory->HasField(Entry.Id)) continue;
            if (!bScanned)
            {
                if (!Presets.Load(LibraryRoot(TEXT("factory")))) break;
                bScanned = true;
            }
            const auto* BuiltIn = Presets.Find(Entry.Id);
            if (BuiltIn && BuiltIn->Text == Entry.Text)
                Result->SetField(Entry.Id, Factory->TryGetField(Entry.Id));
        }
        return Result;
    }

    static FObject Metadata(const FObject& Catalog, const FDreamSFXGraphTextEntry& Entry)
    {
        const TSharedPtr<FJsonObject>* Item = nullptr;
        if (Catalog->TryGetObjectField(Entry.Id, Item) ||
            (!Entry.ParentId.IsEmpty() && Catalog->TryGetObjectField(Entry.ParentId, Item)))
            return Item->ToSharedRef();
        return MakeShared<FJsonObject>();
    }

    static FString Mode(const FObject& Meta)
    {
        const FString Value = String(Meta, TEXT("mode"));
        return Value == TEXT("live") || Value == TEXT("oneshot") ? Value : FString(TEXT("unknown"));
    }

    // Use the same public information in the legacy report and the interactive tool.
    void AddGraphFacts(const FDreamSFXSoundDocument& Doc, const FObject& Value)
    {
        const auto Graph = Doc.GetGraph();
        if (!Graph) return;
        const FString Package = V2::GraphPackageName(Graph->Id);
        Value->SetStringField(TEXT("targetAssetPath"), Package + TEXT(".") + FPackageName::GetLongPackageAssetName(Package));
        Value->SetNumberField(TEXT("previewSeconds"), Graph->DurationSeconds);
        Value->SetNumberField(TEXT("tailLimitSeconds"), Graph->VoiceTailSeconds);
        Value->SetNumberField(TEXT("clockHz"), V2::FGraphInstance::GetControlRate(Graph));
        Value->SetNumberField(TEXT("quantumFrames"), V2::FGraphInstance::GetQuantumFrames());
        Value->SetNumberField(TEXT("seed"), Graph->Seed);
        if (Doc.IsInstance()) Value->SetStringField(TEXT("definitionId"), Doc.ParentName());
        FArray Inputs, States;
        for (const auto& Input : Graph->Inputs)
        {
            auto Description = MakeShared<FJsonObject>();
            Description->SetStringField(TEXT("name"), Input.Name.ToString());
            Description->SetNumberField(TEXT("minimum"), Input.Minimum);
            Description->SetNumberField(TEXT("maximum"), Input.Maximum);
            Description->SetNumberField(TEXT("default"), Input.Default);
            Description->SetBoolField(TEXT("hasAuditionExpression"), Input.bHasAuditionExpression);
            Add(Inputs, Description);
        }
        for (FName State : Graph->StateNames) Add(States, State.ToString());
        Value->SetArrayField(TEXT("inputs"), Inputs);
        Value->SetArrayField(TEXT("states"), States);
        FArray VoiceBanks;
        for (FName Name : V2::FGraphInstance::GetVoiceBankNames(Graph)) Add(VoiceBanks, Name.ToString());
        Value->SetArrayField(TEXT("voiceBanks"), VoiceBanks);
    }

    FObject DescribeGraph(const FDreamSFXSoundDocument& Doc, const FString& Library)
    {
        auto Value = MakeShared<FJsonObject>();
        AddGraphFacts(Doc, Value);
        Value->SetStringField(TEXT("library"), Library);
        Value->SetStringField(TEXT("id"), Doc.Id());
        Value->SetStringField(TEXT("source"), SourceName(Library, Doc.Path()));
        Value->SetBoolField(TEXT("assetExists"), FPackageName::DoesPackageExist(V2::GraphPackageName(Doc.GetGraph()->Id)));
        Value->SetStringField(TEXT("sourceRevision"), Doc.Revision());
        auto Meta = Metadata(EffectiveCatalog(Library, *Doc.Snapshot()), *Doc.Snapshot()->Find(Doc.Id()));
        const FString Recommended = Mode(Meta);
        Value->SetStringField(TEXT("recommendedMode"), Recommended);
        Value->SetStringField(TEXT("description"), String(Meta, TEXT("description")));
        Value->SetStringField(TEXT("spatial"), String(Meta, TEXT("spatial"), TEXT("unknown")));
        if (Recommended != TEXT("unknown")) Value->SetBoolField(TEXT("requiresStop"), Recommended == TEXT("live"));
        const FString Initial = String(Meta, TEXT("initialState"));
        if (!Initial.IsEmpty() && Doc.GetGraph()->StateNames.Contains(FName(*Initial)))
            Value->SetStringField(TEXT("initialState"), Initial);
        Value->SetStringField(TEXT("playback"), TEXT("OneShot: clean component, State unset, Loop false. Live: send a named State, supply game inputs, and explicitly stop. Repeated State=None keeps the previous state."));
        const TSharedPtr<FJsonObject>* Units = nullptr;
        if (Meta->TryGetObjectField(TEXT("units"), Units))
        {
            for (const auto& Input : Value->GetArrayField(TEXT("inputs")))
            {
                const auto& Entry = Input->AsObject();
                FString Unit;
                if ((*Units)->TryGetStringField(Entry->GetStringField(TEXT("name")), Unit))
                    Entry->SetStringField(TEXT("unit"), Unit);
            }
        }
        return Value;
    }

    // Query words and overlapping Chinese pairs let a phrase like "轻柔的菜单确认音"
    // match "轻柔菜单确认音". Ranking is deterministic, with a strong exact-ID boost.
    static TArray<FString> Terms(const FString& Query)
    {
        TArray<FString> Result;
        FString Word;
        auto Flush = [&]()
        {
            if (Word.Len()) Result.AddUnique(Word);
            Word.Reset();
        };
        TCHAR Last = 0;
        for (TCHAR C : Query.Left(240).ToLower())
        {
            if (C >= 0x3400 && C <= 0x9fff)
            {
                Flush();
                if (Last) Result.AddUnique(FString::Chr(Last) + FString::Chr(C));
                Last = C;
            }
            else
            {
                Last = 0;
                if (FChar::IsAlnum(C)) Word.AppendChar(C);
                else Flush();
            }
        }
        Flush();
        if (Result.IsEmpty() && !Query.IsEmpty()) Result.Add(Query.Left(240).ToLower());
        return Result;
    }

    void Search(const FObject& Args, FAgentReply& Out)
    {
        const FString Scope = String(Args, TEXT("library"), TEXT("both"));
        const FString Filter = String(Args, TEXT("mode"));
        const FString Query = String(Args, TEXT("query")).TrimStartAndEnd().Left(240).ToLower();
        const auto Words = Terms(Query);
        const int32 Limit = FMath::Clamp(int32(Number(Args, TEXT("limit"), 8)), 1, 100);
        if (Scope == TEXT("waves"))
        {
            if (!Filter.IsEmpty()) { Out.Fail(TEXT("DSFX300"), TEXT("Playback mode filters are only available for .dsfx libraries.")); return; }
            auto& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
            if (IsRunningCommandlet()) Registry.ScanPathsSynchronous({TEXT("/Game")}, false);
            TArray<FAssetData> Found;
            Registry.GetAssetsByClass(USoundWave::StaticClass()->GetClassPathName(), Found, false);
            TArray<FAssetData> Results;
            for (const auto& Asset : Found)
            {
                const FString Object = Asset.GetObjectPathString();
                if (!Object.StartsWith(TEXT("/Game/"))) continue;
                if (Query.StartsWith(TEXT("/game/")) ? !Object.StartsWith(Query) : !Object.Contains(Query)) continue;
                Results.Add(Asset);
            }
            Results.Sort([](const auto& A, const auto& B){ return A.PackageName.LexicalLess(B.PackageName); });
            FArray Records;
            for (const auto& Asset : Results)
            {
                if (Records.Num() >= Limit) break;
                auto Row = MakeShared<FJsonObject>();
                Row->SetStringField(TEXT("library"), TEXT("waves"));
                Row->SetStringField(TEXT("wave"), Asset.GetObjectPathString());
                float Duration = 0.f;
                int32 Channels = 0;
                if (Asset.GetTagValue(TEXT("Duration"), Duration) && Duration > 0.f) Row->SetNumberField(TEXT("durationSeconds"), Duration);
                if (Asset.GetTagValue(TEXT("NumChannels"), Channels) && Channels > 0) Row->SetNumberField(TEXT("channels"), Channels);
                Add(Records, Row);
            }
            Out.Data->SetNumberField(TEXT("total"), Results.Num());
            Out.Data->SetBoolField(TEXT("indexing"), Registry.IsLoadingAssets());
            Out.Data->SetArrayField(TEXT("matches"), Records);
            Out.Summary = FString::Printf(TEXT("%d indexed SoundWaves. Showing %d. Use wave with wrap to create a player."), Results.Num(), Records.Num());
            return;
        }
        struct FMatch { int32 Score; FString Key; FObject Result; };
        TArray<FMatch> Matches;
        int32 LibraryIssues = 0;
        for (const FString& Library : {FString(TEXT("project")), FString(TEXT("factory"))})
        {
            if (Scope != TEXT("both") && Scope != Library) continue;
            FDreamSFXLibrarySnapshot Snapshot;
            TArray<FDreamSFXSourceDiagnostic> Problems;
            Snapshot.Load(LibraryRoot(Library), &Problems);
            LibraryIssues += Problems.Num();
            const auto Catalog = EffectiveCatalog(Library, Snapshot);
            for (const auto& Entry : Snapshot.Entries)
            {
                const auto Meta = Metadata(Catalog, Entry);
                const FString Recommended = Mode(Meta);
                if (!Filter.IsEmpty() && Filter != Recommended) continue;
                const FString Description = String(Meta, TEXT("description"));
                const auto* Definition = Entry.ParentId.IsEmpty() ? &Entry : Snapshot.Find(Entry.ParentId);
                TArray<FString> Lines, Inputs;
                if (Definition) Definition->Text.ParseIntoArrayLines(Lines);
                for (const auto& Line : Lines)
                {
                    if (!Line.TrimStart().StartsWith(TEXT("input "))) continue;
                    TArray<FString> Parts;
                    Line.ParseIntoArrayWS(Parts);
                    if (Parts.Num() >= 2) Inputs.Add(Parts[1]);
                }
                const FString Features = Entry.Id + TEXT(" ") + Description + TEXT(" ") + FString::Join(Inputs, TEXT(" "));
                int32 Score = Entry.Id == Query ? 10000 : (!Query.IsEmpty() && Features.Contains(Query) ? 100 : 0);
                FArray Reason;
                for (const FString& Term : Words)
                {
                    if (!Features.Contains(Term)) continue;
                    Score += Entry.Id.Contains(Term) ? 6 : 4;
                    Add(Reason, Term);
                }
                if (Score == 0 && !Query.IsEmpty()) continue;
                auto Result = MakeShared<FJsonObject>();
                Result->SetStringField(TEXT("id"), Entry.Id);
                Result->SetStringField(TEXT("library"), Library);
                Result->SetStringField(TEXT("source"), SourceName(Library, Entry.Path));
                Result->SetStringField(TEXT("recommendedMode"), Recommended);
                Result->SetStringField(TEXT("description"), Description);
                Result->SetArrayField(TEXT("matched"), Reason);
                FArray Names;
                for (const auto& Input : Inputs) Add(Names, Input);
                Result->SetArrayField(TEXT("inputs"), Names);
                Matches.Add({Score + (Library == TEXT("project") ? 1 : 0), Library + TEXT("/") + Entry.Id, Result});
            }
        }
        Matches.Sort([](const FMatch& A, const FMatch& B){ return A.Score == B.Score ? A.Key < B.Key : A.Score > B.Score; });
        FArray Rows;
        for (int32 I = 0; I < FMath::Min(Limit, Matches.Num()); ++I) Add(Rows, Matches[I].Result);
        Out.Summary = FString::Printf(TEXT("%d matching sounds. Showing %d. Use describe before playback."), Matches.Num(), Rows.Num());
        Out.Data->SetNumberField(TEXT("total"), Matches.Num());
        Out.Data->SetNumberField(TEXT("indexIssues"), LibraryIssues);
        Out.Data->SetArrayField(TEXT("matches"), Rows);
        if (LibraryIssues > 0) Add(Out.Next, FString(TEXT("Some source headers are invalid or duplicated. Run check with all=true in the affected library.")));
    }
}
