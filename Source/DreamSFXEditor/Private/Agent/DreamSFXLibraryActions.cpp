#include "Agent/DreamSFXAgentInternal.h"
#include "DreamSFXGraphAsset.h"
#include "DreamSFXGraphPreview.h"
#include "MetasoundSource.h"
#include "Misc/PackageName.h"

namespace DreamSFX::Agent
{
    static void AddDiagnostic(FAgentReply& Out, const FString& Library, const FDreamSFXSourceDiagnostic& Issue)
    {
        FString Hint;
        if (Issue.Code == TEXT("DSFX222")) Hint = TEXT("Keep exactly one definition or instance per sound ID.");
        if (Issue.Code == TEXT("DSFX223")) Hint = TEXT("Copy the base definition into this library or use the instance action.");
        if (Issue.Code == TEXT("DSFX225")) Hint = TEXT("Check the input name and numeric range with describe.");
        Out.Issue(Issue.Code, Issue.Message, SourceName(Library, Issue.Path), Issue.Line, Issue.Column, Hint);
    }

    static void CreateInstance(const FObject& Args, FDreamSFXSoundDocument& Doc, FAgentReply& Out)
    {
        const FString Name = String(Args, TEXT("name"));
        if (!SafeName(Name) || Name == Doc.Id())
        {
            Out.Fail(TEXT("DSFX302"), TEXT("Choose a unique lower-case ID using letters, digits, dots, underscores or dashes."));
            return;
        }
        TMap<FName, double> Values;
        for (const auto& Parameter : Doc.Parameters())
            if (Doc.HasOverride(Parameter)) Values.Add(Parameter.Node, Doc.Value(Parameter));

        const TSharedPtr<FJsonObject>* Inputs = nullptr;
        if (Args->TryGetObjectField(TEXT("inputs"), Inputs))
        {
            TSet<FName> Seen;
            for (const auto& Pair : (*Inputs)->Values)
            {
                const FString Key(*Pair.Key);
                const auto* In = Doc.GetGraph()->Inputs.FindByPredicate([&](const auto& Input)
                {
                    return Input.Name.ToString().Equals(Key, ESearchCase::IgnoreCase);
                });
                double Val = 0;
                if (!In || Seen.Contains(In->Name) || !Pair.Value->TryGetNumber(Val) || !FMath::IsFinite(Val) ||
                    !FMath::IsWithinInclusive(Val, In->Minimum, In->Maximum))
                {
                    Out.Fail(TEXT("DSFX225"), FString::Printf(TEXT("Invalid or repeated input '%s'. Check its range with describe."), *Key));
                    return;
                }
                Seen.Add(In->Name);
                Values.Add(In->Name, Val);
            }
        }
        FString Error;
        if (!Doc.Snapshot()->AreSourcesCurrent(Doc.Id(), Doc.Dependencies(), Error))
        {
            Out.Fail(TEXT("DSFX303"), Error);
            return;
        }
        TArray<FString> Created;
        const bool bCreated = Doc.CreateProjectInstance(LibraryRoot(TEXT("project")), Name, Error, Values, &Created);
        for (const auto& File : Created) Out.Written(ProjectRelative(File), TEXT("created"));
        if (!bCreated)
        {
            Out.Fail(TEXT("DSFX304"), Error);
            return;
        }
        Out.Summary = TEXT("Created project instance ") + Doc.Id() + TEXT(". No Content assets built.");
        Out.Data = DescribeGraph(Doc, TEXT("project"));
        Add(Out.Next, FString(TEXT("Check or render the new project ID. Build only when the result is ready.")));
    }

    static void Build(const FString& Library, FDreamSFXSoundDocument& Doc, FAgentReply& Out)
    {
        FString Error;
        if (Library == TEXT("factory"))
        {
            FDreamSFXLibrarySnapshot Project;
            TArray<FDreamSFXSourceDiagnostic> Issues;
            Project.Load(LibraryRoot(TEXT("project")), &Issues);
            if (Project.Find(Doc.Id()) || Issues.ContainsByPredicate([&](const auto& I){ return I.Code == TEXT("DSFX222") && I.Message.EndsWith(TEXT(": ") + Doc.Id()); }))
            {
                Out.Fail(TEXT("DSFX305"), TEXT("This ID also exists in the project. Build the project copy or create an instance with a unique ID."));
                return;
            }
        }
        const FString Package = V2::GraphPackageName(Doc.GetGraph()->Id);
        if (!AssetAvailableForWrite(Package, Error))
        {
            Out.Fail(TEXT("DSFX306"), Error);
            return;
        }
        const bool bExisted = FPackageName::DoesPackageExist(Package);
        bool bWritten = false;
        UMetaSoundSource* Asset = Doc.SaveAsset(Error, false, &bWritten, true);
        if (!Asset)
        {
            Out.Fail(TEXT("DSFX229"), Error);
            return;
        }
        const FString Status = !bWritten ? TEXT("unchanged") : bExisted ? TEXT("saved") : TEXT("created");
        if (bWritten) Out.Written(Asset->GetPathName(), Status);
        Out.Data = DescribeGraph(Doc, Library);
        Out.Data->SetStringField(TEXT("status"), Status);
        Out.Data->SetStringField(TEXT("assetPath"), Asset->GetPathName());
        Out.Summary = FString::Printf(TEXT("MetaSound %s for %s."), *Status, *Doc.Id());
    }

    void ProcessLibrary(const FString& Action, const FObject& Args, FAgentReply& Out)
    {
        const FString Library = String(Args, TEXT("library"), TEXT("project"));
        const FString Id = String(Args, TEXT("id"));
        const bool bAll = Action == TEXT("check") && Flag(Args, TEXT("all"));
        if (bAll == !Id.IsEmpty())
        {
            Out.Fail(TEXT("DSFX300"), TEXT("Supply an ID, or for check select all=true without an ID."));
            return;
        }
        auto Files = MakeShared<FDreamSFXLibrarySnapshot, ESPMode::ThreadSafe>();
        TArray<FDreamSFXSourceDiagnostic> Problems;
        Files->Load(LibraryRoot(Library), &Problems);
        if (bAll || !Files->Find(Id))
            for (const auto& Issue : Problems) AddDiagnostic(Out, Library, Issue);
        if (!bAll && !Files->Find(Id))
        {
            Out.Fail(TEXT("DSFX227"), TEXT("Sound ID not found or ambiguous in ") + Library + TEXT(": ") + Id, TEXT("source-error"));
            Add(Out.Next, FString(TEXT("Use find, then pass both library and id.")));
            return;
        }
        if (Files->Entries.IsEmpty())
        {
            Out.Fail(TEXT("DSFX226"), TEXT("No valid .dsfx files in the selected library."), TEXT("source-error"));
            return;
        }

        FArray Checked;
        int32 ValidCount = 0;
        for (const auto& Entry : Files->Entries)
        {
            if (!bAll && Entry.Id != Id) continue;
            FDreamSFXSoundDocument Doc;
            FDreamSFXSourceDiagnostic Issue;
            FString Error;
            bool bValid = Doc.LoadFromSnapshot(Files, Entry.Id, Error, {}, {}, &Issue);
            if (!bValid)
            {
                if (Issue.Code.IsEmpty()) Issue = {Entry.Path, TEXT("DSFX210"), Error};
                AddDiagnostic(Out, Library, Issue);
            }
            if (Action == TEXT("check"))
            {
                if (bValid && !V2::BuildGraphPreview(Doc.GetGraph(), Error))
                {
                    bValid = false;
                    Out.Issue(TEXT("DSFX228"), Error, SourceName(Library, Entry.Path));
                }
                if (bValid) ++ValidCount;
                auto Row = MakeShared<FJsonObject>();
                Row->SetStringField(TEXT("id"), Entry.Id);
                Row->SetBoolField(TEXT("ok"), bValid);
                if (bValid)
                {
                    const FString Package = V2::GraphPackageName(Doc.GetGraph()->Id);
                    Row->SetStringField(TEXT("targetAssetPath"), Package + TEXT(".") + FPackageName::GetLongPackageAssetName(Package));
                }
                Add(Checked, Row);
                continue;
            }
            if (!bValid)
            {
                Out.Fail(Issue.Code, Error, TEXT("source-error"));
                return;
            }
            if (Action == TEXT("describe"))
            {
                Out.Data = DescribeGraph(Doc, Library);
                Out.Summary = FString::Printf(TEXT("%s: %d inputs, %d states, recommended playback %s."),
                    *Id, Doc.GetGraph()->Inputs.Num(), Doc.GetGraph()->StateNames.Num(), *String(Out.Data, TEXT("recommendedMode")));
            }
            else if (Action == TEXT("instance")) CreateInstance(Args, Doc, Out);
            else if (Action == TEXT("build")) Build(Library, Doc, Out);
            else ProcessAudio(Action, Args, Doc, Out);
            return;
        }
        Out.Data->SetStringField(TEXT("scope"), bAll ? TEXT("library") : TEXT("selected"));
        Out.Data->SetStringField(TEXT("library"), Library);
        Out.Data->SetNumberField(TEXT("validated"), ValidCount);
        Out.Data->SetArrayField(TEXT("results"), Checked);
        Out.Summary = FString::Printf(TEXT("Validated %d of %d %s sounds, %d diagnostics. No assets written."),
            ValidCount, Checked.Num(), *Library, Out.Diagnostics.Num());
        if (!Out.Diagnostics.IsEmpty()) Out.Fail(TEXT("DSFX307"), Out.Summary, TEXT("source-error"));
    }
}
