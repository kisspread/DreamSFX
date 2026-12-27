#include "DreamSFXSoundDocument.h"
#include "DreamSFXGraphPreview.h"
#include "DreamSFXGraphAsset.h"
#include "DreamSFXPreviewSubsystem.h"
#include "DreamSFXSourceSave.h"
#include "DreamSFXSafePaths.h"
#include "Editor.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/SecureHash.h"
#include "Serialization/Archive.h"


namespace
{
    bool ValidId(const FString& Id)
    {
        if (Id.IsEmpty() || Id.Len() > 96) return false;
        for (const TCHAR Ch : Id)
            if (!(Ch >= 'a' && Ch <= 'z') && !(Ch >= '0' && Ch <= '9') && Ch != '-' && Ch != '_' && Ch != '.') return false;
        return true;
    }

    DreamSFX::V2::FGraphPtr CompileGraph(const FString& Text, const FString& Path, FString& Error,
        FDreamSFXSourceDiagnostic* Diagnostic)
    {
        auto Result = DreamSFX::V2::FGraphCompiler::Compile(Text);
        if (!Result.Graph)
        {
            if (Diagnostic && !Result.Errors.IsEmpty())
            {
                const auto& Failure = Result.Errors[0];
                *Diagnostic = {Path, Failure.Code, Failure.Message};
                FString Line, Column;
                if (Failure.Pointer.Split(TEXT(":"), &Line, &Column))
                {
                    LexTryParseString(Diagnostic->Line, *Line);
                    LexTryParseString(Diagnostic->Column, *Column);
                }
            }
            for (const auto& Failure : Result.Errors)
                Error += Failure.Code + TEXT(" ") + Failure.Pointer + TEXT(" ") + Failure.Message + TEXT("\n");
        }
        return Result.Graph;
    }

    struct FInstanceStatement
    {
        FString Text;
        int32 Line, Column;
    };

    TArray<FInstanceStatement> Statements(const FString& Text)
    {
        TArray<FString> Lines;
        Text.ParseIntoArrayLines(Lines, false);
        TArray<FInstanceStatement> Result;
        for (int32 Index = 0; Index < Lines.Num(); ++Index)
        {
            FString& Line = Lines[Index];
            int32 Comment;
            if (Line.FindChar('#', Comment)) Line.LeftInline(Comment);
            int32 Indent = 0;
            while (Indent < Line.Len() && FChar::IsWhitespace(Line[Indent])) ++Indent;
            if (Indent < Line.Len()) Result.Add({Line.Mid(Indent).TrimEnd(), Index + 1, Indent + 1});
        }
        return Result;
    }

    bool Header(const FString& Text, FDreamSFXGraphTextEntry& Entry, int32& LineNumber)
    {
        TArray<FString> Words;
        for (int32 Start = 0; Start < Text.Len(); ++LineNumber)
        {
            int32 End = Start;
            while (End < Text.Len() && Text[End] != '\n') ++End;
            FString Line = Text.Mid(Start, End - Start);
            int32 Comment;
            if (Line.FindChar('#', Comment)) Line.LeftInline(Comment);
            Line.ParseIntoArrayWS(Words);
            if (!Words.IsEmpty())
            {
                const bool bDefinition = Words.Num() == 2 && Words[0] == TEXT("sound") && ValidId(Words[1]);
                const bool bInstance = Words.Num() == 4 && Words[0] == TEXT("instance") &&
                    Words[2] == TEXT("of") && ValidId(Words[1]) && ValidId(Words[3]);
                if (!bDefinition && !bInstance) return false;
                const int32 KeywordEnd = Line.Find(Words[0], ESearchCase::CaseSensitive) + Words[0].Len();
                const int32 IdStart = Line.Find(Words[1], ESearchCase::CaseSensitive, ESearchDir::FromStart, KeywordEnd);
                if (IdStart == INDEX_NONE) return false;
                Entry.Id = Words[1];
                Entry.Kind = bDefinition ? TEXT("definition") : TEXT("instance");
                if (bInstance) Entry.ParentId = Words[3];
                Entry.DeclarationIdOffset = Start + IdStart;
                return true;
            }
            Start = End + 1;
        }
        return false;
    }
    FString InstanceText(const FString& Id,const FString& Mother,const TMap<FName,double>& Values)
    {
        FString Out=TEXT("instance ")+Id+TEXT(" of ")+Mother+TEXT("\n");
        TArray<FName> Keys;Values.GetKeys(Keys);Keys.Sort(FNameLexicalLess());
        for(FName K:Keys)Out+=FString::Printf(TEXT("%s = %.17g\n"),*K.ToString(),Values[K]);
        return Out;
    }
    constexpr int64 MaxSoundSourceBytes = 4LL * 1024 * 1024;

    bool ReadSoundSource(const FString& Path, const FString& Root, FString& Text)
    {
        if (!DreamSFX::Agent::IsLocalPath(Path, Root)) return false;
        TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*Path, FILEREAD_Silent));
        if (!Reader) return false;
        const int64 Bytes = Reader->TotalSize();
        return Bytes >= 0 && Bytes <= MaxSoundSourceBytes &&
            FFileHelper::LoadFileToString(Text, *Reader) && Reader->Close();
    }

    // Stage the complete pair before publishing either file. Temporary suffixes are never
    // indexed as sources. A failed second publication can undo only our own unchanged file.
    struct FNewSoundText
    {
        FString Path;
        FString Stage;
        TArray<uint8> Bytes;
        FDateTime PublishedAt;
        bool bPublished = false;

        explicit FNewSoundText(const FDreamSFXGraphTextEntry& Entry) : Path(Entry.Path)
        {
            const FTCHARToUTF8 Utf8(*Entry.Text);
            if (Utf8.Length() > 0 && Utf8.Length() <= MaxSoundSourceBytes)
                Bytes.Append(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
        }

        bool Matches(const FString& File) const
        {
            TUniquePtr<FArchive> Reader(IFileManager::Get().CreateFileReader(*File, FILEREAD_Silent));
            if (!Reader || Reader->TotalSize() != Bytes.Num()) return false;
            TArray<uint8> Content;
            Content.SetNumUninitialized(Bytes.Num());
            Reader->Serialize(Content.GetData(), Content.Num());
            return Reader->Close() && !Reader->IsError() && Content == Bytes;
        }

        bool Prepare(const FString& Root)
        {
            using DreamSFX::Agent::IsLocalPath;
            auto& Files = IFileManager::Get();
            if (Bytes.IsEmpty() || !IsLocalPath(Path, Root) || Files.FileExists(*Path) || Files.DirectoryExists(*Path) ||
                !Files.MakeDirectory(*FPaths::GetPath(Path), true)) return false;
            const FString Temp = Path + TEXT(".stage-") + FGuid::NewGuid().ToString(EGuidFormats::Digits);
            if (!IsLocalPath(Temp, Root)) return false;
            TUniquePtr<FArchive> Writer(Files.CreateFileWriter(*Temp, FILEWRITE_NoReplaceExisting | FILEWRITE_Silent));
            if (!Writer) return false;
            Stage = Temp;
            Writer->Serialize(Bytes.GetData(), Bytes.Num());
            const bool bOK = Writer->Close() && !Writer->IsError();
            Writer.Reset();
            return bOK && IsLocalPath(Stage, Root) && Matches(Stage);
        }

        bool Publish(const FString& Root)
        {
            using DreamSFX::Agent::IsLocalPath;
            auto& Files = IFileManager::Get();
            if (!IsLocalPath(Path, Root) || !IsLocalPath(Stage, Root) || Files.FileExists(*Path) ||
                Files.DirectoryExists(*Path) || !Matches(Stage) ||
                !Files.Move(*Path, *Stage, false, false, false, true)) return false;
            Stage.Reset();
            PublishedAt = Files.GetTimeStamp(*Path);
            bPublished = true;
            return true;
        }

        void CleanUp(const FString& Root, bool bSuccess, FString& Error, TArray<FString>* CreatedFiles) const
        {
            using DreamSFX::Agent::IsLocalPath;
            auto& Files = IFileManager::Get();
            if (!Stage.IsEmpty() && IsLocalPath(Stage, Root)) Files.Delete(*Stage, false, false, true);
            if (!bPublished) return;
            if (!bSuccess)
            {
                if (IsLocalPath(Path, Root) && Files.GetTimeStamp(*Path) == PublishedAt &&
                    Matches(Path) && Files.Delete(*Path, false, false, true)) return;
                Error += TEXT(" File changed or could not be rolled back: ") + Path;
            }
            if (CreatedFiles) CreatedFiles->Add(Path);
        }
    };
}

bool FDreamSFXLibrarySnapshot::Load(const FString& Folder, TArray<FDreamSFXSourceDiagnostic>* Diagnostics)
{
    Root = FPaths::ConvertRelativePathToFull(Folder);
    FPaths::NormalizeDirectoryName(Root);
    Entries.Reset();
    Error.Reset();
    TArray<FString> Files;
    TMap<FString, int32> Ids;
    TSet<FString> DuplicateIds;
    const auto Report = [&](const FString& Path, const TCHAR* Code, const FString& Message, int32 Line, int32 Column)
    {
        if (Error.IsEmpty()) Error = Path + TEXT(": ") + Message;
        if (Diagnostics) Diagnostics->Add({Path, Code, Message, Line, Column});
    };
    using DreamSFX::Agent::IsLocalPath;
    if (Folder.IsEmpty() || !IsLocalPath(Root, Root) || FPaths::FileExists(Root))
    {
        Report(Root, TEXT("DSFX220"), TEXT("Expected a local sound library folder without links"), 0, 0);
        return false;
    }
    // Test directories before descending. Filtering the results of FindFilesRecursive
    // would still traverse junctions, including cycles and unrelated source trees.
    auto& Platform = FPlatformFileManager::Get().GetPlatformFile();
    TArray<FString> Pending;
    if (Platform.DirectoryExists(*Root)) Pending.Add(Root);
    while (!Pending.IsEmpty())
    {
        const FString Directory = Pending.Pop(EAllowShrinking::No);
        if (!IsLocalPath(Directory, Root) || !Platform.IterateDirectory(*Directory, [&](const TCHAR* Found, bool bDirectory)
        {
            const FString Path(Found);
            if (!bDirectory && !Path.EndsWith(TEXT(".dsfx"), ESearchCase::IgnoreCase)) return true;
            if (!IsLocalPath(Path, Root)) return true;
            if (bDirectory) Pending.Add(Path);
            else Files.Add(Path);
            return true;
        }))
        {
            Report(Directory, TEXT("DSFX220"), TEXT("Cannot inspect sound library folder"), 0, 0);
            if (!Diagnostics) return false;
        }
    }
    Files.Sort();
    for (const FString& Path : Files)
    {
        FDreamSFXGraphTextEntry Entry;
        Entry.Path = Path;
        if (!ReadSoundSource(Path, Root, Entry.Text))
        {
            Report(Path, TEXT("DSFX220"), TEXT("Cannot read local sound text or file exceeds 4 MiB"), 0, 0);
            if (!Diagnostics) return false;
            continue;
        }
        int32 Line = 1;
        if (!Header(Entry.Text, Entry, Line))
        {
            Report(Path, TEXT("DSFX221"), TEXT("Expected a sound or instance declaration"), Line, 1);
            if (!Diagnostics) return false;
            continue;
        }
        if (const int32* Previous = Ids.Find(Entry.Id))
        {
            const FString Message = TEXT("Duplicate sound ID: ") + Entry.Id;
            Report(Path, TEXT("DSFX222"), Message, Line, 1);
            if (!Diagnostics) return false;
            if (!DuplicateIds.Contains(Entry.Id))
            {
                Report(Entries[*Previous].Path, TEXT("DSFX222"), Message, 0, 0);
                DuplicateIds.Add(Entry.Id);
            }
            continue;
        }
        Ids.Add(Entry.Id, Entries.Num());
        Entries.Add(MoveTemp(Entry));
    }
    if (!DuplicateIds.IsEmpty())
        Entries.RemoveAll([&](const FDreamSFXGraphTextEntry& Entry) { return DuplicateIds.Contains(Entry.Id); });
    return Error.IsEmpty();
}

const FDreamSFXGraphTextEntry* FDreamSFXLibrarySnapshot::Find(const FString& Id) const
{
    return Entries.FindByPredicate([&](const auto& Entry) { return Entry.Id == Id; });
}

bool FDreamSFXLibrarySnapshot::TryCategory(const FDreamSFXGraphTextEntry& Entry, TArray<FString>& Out) const
{
    const auto* Mother = Entry.ParentId.IsEmpty() ? nullptr : Find(Entry.ParentId);
    FString Relative = FPaths::GetPath(Mother ? Mother->Path : Entry.Path) / TEXT("_");
    FPaths::MakePathRelativeTo(Relative, *(Root / TEXT("_")));
    FPaths::GetPath(Relative).ParseIntoArray(Out, TEXT("/"));
    if (Out.Num() > 0 && Out[0] == TEXT("Definitions")) Out.RemoveAt(0);
    return !Out.IsEmpty();
}

bool FDreamSFXLibrarySnapshot::AreSourcesCurrent(const FString& Id, const TArray<FString>& Dependencies, FString& OutError) const
{
    TArray<FString> Selected = Dependencies;
    Selected.Add(Id);
    for (const auto& SelectedId : Selected)
    {
        const auto* Entry = Find(SelectedId);
        FString Current;
        if (!Entry || !ReadSoundSource(Entry->Path, Root, Current) || Current != Entry->Text)
        {
            OutError = TEXT("Sound text changed on disk: ") + SelectedId;
            return false;
        }
    }
    return true;
}

bool FDreamSFXSoundDocument::Load(const FString& Root, const FString& Id, FString& Error)
{
    auto Snapshot = MakeShared<FDreamSFXLibrarySnapshot, ESPMode::ThreadSafe>();
    if (!Snapshot->Load(Root)) { Error = Snapshot->Error; return false; }
    return LoadFromSnapshot(Snapshot, Id, Error);
}

bool FDreamSFXSoundDocument::LoadFromSnapshot(FSnapshot Snapshot, const FString& Id, FString& Error,
    const FString& DraftText, const FString& Baseline, FDreamSFXSourceDiagnostic* Diagnostic)
{
    const auto* Entry = Snapshot ? Snapshot->Find(Id) : nullptr;
    if (!Entry) { Error = TEXT("Sound not found: ") + Id; return false; }
    if (!DraftText.IsEmpty() && Entry->Text != Baseline) { Error = TEXT("Instance changed on disk. Reload or save a copy."); return false; }
    FDreamSFXSoundDocument Next;
    Next.Library = Snapshot;
    Next.SelectedId = Id;
    Next.SelectedPath = Entry->Path;
    Next.LoadedText = Entry->Text;
    Next.Draft = DraftText;
    Next.MotherId = Entry->ParentId;
    const auto Fail = [&](const TCHAR* Code, const FString& Message, int32 Line = 0, int32 Column = 0)
    {
        Error = Message;
        if (Diagnostic) *Diagnostic = {Entry->Path, Code, Message, Line, Column};
        return false;
    };
    if (Next.IsInstance())
    {
        const auto* Mother = Snapshot->Find(Entry->ParentId);
        if (!Mother || !Mother->ParentId.IsEmpty())
            return Fail(TEXT("DSFX223"), TEXT("Instance requires a sound definition in this library: ") + Entry->ParentId);
        auto Parent = CompileGraph(Mother->Text, Mother->Path, Error, Diagnostic);
        if (!Parent) return false;
        const auto Lines=Statements(DraftText.IsEmpty()?Entry->Text:DraftText);
        FString Resolved=Mother->Text;
        const int32 NameAt = Mother->DeclarationIdOffset;
        if (NameAt == INDEX_NONE || !Resolved.Mid(NameAt, Mother->Id.Len()).Equals(Mother->Id, ESearchCase::CaseSensitive))
            return Fail(TEXT("DSFX224"), TEXT("Cannot locate the mother sound ID"));
        Resolved.RemoveAt(NameAt, Mother->Id.Len());
        Resolved.InsertAt(NameAt, Id);
        for(const auto& In:Parent->Inputs)
            Next.Controls.Add({In.Name,TEXT("default"),In.Name.ToString(),In.Name.ToString(),TEXT(""),In.Minimum,In.Maximum,In.Default,false});
        for(int32 I=1;I<Lines.Num();++I)
        {
            const auto& Statement = Lines[I];
            FString K,V;
            if (!Statement.Text.Split(TEXT("="), &K, &V))
                return Fail(TEXT("DSFX225"), TEXT("Expected input = value"), Statement.Line, Statement.Column);
            K.TrimStartAndEndInline();V.TrimStartAndEndInline();const FName Key(K);
            const auto* In=Parent->Inputs.FindByPredicate([&](const auto& P){return P.Name==Key;});
            double Value=0;
            if(!In||!LexTryParseString(Value,*V)||!FMath::IsFinite(Value)||!FMath::IsWithinInclusive(Value,In->Minimum,In->Maximum)||Next.Instance.Contains(Key))
                return Fail(TEXT("DSFX225"), TEXT("Expected one declared input and a value inside its range: ") + K,
                    Statement.Line, Statement.Column);
            Next.Instance.Add(Key,Value);Resolved+=FString::Printf(TEXT("\nbind %s = %.17g\n"),*K,Value);
        }
        Next.Graph=CompileGraph(Resolved, Mother->Path, Error, Diagnostic);
        Next.CacheKey = Mother->Text + Resolved;
    }
    else
    {
        Next.Graph = CompileGraph(Entry->Text, Entry->Path, Error, Diagnostic);
        Next.CacheKey = Entry->Text;
    }
    if (!Next.Graph) return false;
    if (Next.Graph->Id != FName(*Id))
        return Fail(TEXT("DSFX224"), TEXT("Compiled sound ID differs from the source declaration"));
    FTCHARToUTF8 Bytes(*Next.CacheKey);
    Next.CacheKey = FMD5::HashBytes(reinterpret_cast<const uint8*>(Bytes.Get()), Bytes.Length());
    *this = MoveTemp(Next);
    return true;
}

bool FDreamSFXSoundDocument::HasOverride(const FDreamSFXInstanceParameter& Parameter) const
{
    return Instance.Contains(Parameter.Node);
}
double FDreamSFXSoundDocument::Value(const FDreamSFXInstanceParameter& Parameter) const
{
    const double* V=Instance.Find(Parameter.Node);return V?*V:Parameter.Default;
}
bool FDreamSFXSoundDocument::SetOverride(const FDreamSFXInstanceParameter& Parameter,TOptional<double> Value,FString& Error)
{
    if(!IsInstance()){Error=TEXT("Create an instance to override its inputs");return false;}
    auto Fields=Instance;if(Value)Fields.Add(Parameter.Node,*Value);else Fields.Remove(Parameter.Node);
    return LoadFromSnapshot(Library,SelectedId,Error,InstanceText(SelectedId,MotherId,Fields),LoadedText);
}

bool FDreamSFXSoundDocument::Save(FString& Error)
{
    if (!IsDirty()) return true;
    if (!Library->AreSourcesCurrent(SelectedId, Dependencies(), Error)) return false;
    const auto Result = FDreamSFXSourceSave::Save(SelectedPath, LoadedText, Draft);
    if (!Result.bSuccess) { Error = Result.Error; return false; }
    return Load(Root(), Id(), Error);
}

bool FDreamSFXSoundDocument::CreateInstance(const FString&, const FString& Name, FString& Error)
{
    if (!IsLoaded()) { Error = TEXT("Load a sound before creating an instance"); return false; }
    return CreateProjectInstance(Root(), Name, Error);
}

bool FDreamSFXSoundDocument::CreateProjectInstance(const FString& ProjectRoot, const FString& Name, FString& Error,
    const TMap<FName,double>& Overrides, TArray<FString>* CreatedFiles)
{
    const FString NewId = Name.TrimStartAndEnd().ToLower().Replace(TEXT(" "), TEXT("-"));
    if (!IsLoaded() || !ValidId(NewId) || FName(*NewId).IsNone())
    { Error = TEXT("Load a sound and enter a valid project instance name"); return false; }
    auto Project = MakeShared<FDreamSFXLibrarySnapshot, ESPMode::ThreadSafe>();
    if (!Project->Load(ProjectRoot)) { Error = Project->Error; return false; }
    const auto* Mother = Library->Find(IsInstance() ? MotherId : SelectedId);
    if (!Mother || NewId == Mother->Id || Project->Find(NewId)) { Error = TEXT("Enter a unique project instance name"); return false; }
    const FString InstancePath = Project->Root / TEXT("Instances") / (NewId + TEXT(".instance.dsfx"));
    if (!DreamSFX::Agent::IsLocalPath(InstancePath, Project->Root) || FPaths::FileExists(InstancePath) || FPaths::DirectoryExists(InstancePath))
    { Error = TEXT("Project instance path is linked or already occupied"); return false; }
    for (const auto& Pair : Overrides)
    {
        const auto* Input = Graph->Inputs.FindByPredicate([&](const auto& In){ return In.Name == Pair.Key; });
        if (!Input || !FMath::IsFinite(Pair.Value) || !FMath::IsWithinInclusive(Pair.Value, Input->Minimum, Input->Maximum))
        { Error = TEXT("Expected an input within its declared range"); return false; }
    }
    TArray<FNewSoundText> Pending;
    if (const auto* Existing = Project->Find(Mother->Id))
    {
        if (Existing->Text != Mother->Text) { Error = TEXT("Project contains a different graph with this ID"); return false; }
    }
    else
    {
        TArray<FString> Category;
        Library->TryCategory(*Mother, Category);
        auto& Copy = Project->Entries.Add_GetRef(*Mother);
        Copy.Path = Project->Root / TEXT("Definitions") / FString::Join(Category, TEXT("/")) / FPaths::GetCleanFilename(Mother->Path);
        Pending.Emplace(Copy);
    }
    auto& Child = Project->Entries.AddDefaulted_GetRef();
    Child.Path = InstancePath;
    Child.Text = InstanceText(NewId, Mother->Id, Overrides);
    int32 Line = 1;
    if (!Header(Child.Text, Child, Line)) { Error = TEXT("Invalid instance declaration"); return false; }
    Pending.Emplace(Child);
    Project->Entries.Sort([](const auto& A, const auto& B){ return A.Path < B.Path; });

    // Validate the exact proposed source pair first, including generated bind statements.
    FDreamSFXSoundDocument Candidate;
    if (!Candidate.LoadFromSnapshot(Project, NewId, Error) ||
        !Library->AreSourcesCurrent(SelectedId, Dependencies(), Error)) return false;
    const bool bSaved = [&]()
    {
        for (auto& Item : Pending)
            if (!Item.Prepare(Project->Root)) { Error = TEXT("Cannot stage new local sound source at ") + Item.Path; return false; }
        for (auto& Item : Pending)
            if (!Item.Publish(Project->Root)) { Error = TEXT("Cannot publish new sound source at ") + Item.Path; return false; }
        return Project->AreSourcesCurrent(NewId, Candidate.Dependencies(), Error);
    }();
    for (int32 Index = Pending.Num() - 1; Index >= 0; --Index)
        Pending[Index].CleanUp(Project->Root, bSaved, Error, bSaved ? nullptr : CreatedFiles);
    if (!bSaved) return false;
    if (CreatedFiles) for (const auto& Item : Pending) CreatedFiles->Add(Item.Path);
    *this = MoveTemp(Candidate);
    return true;
}

UMetaSoundSource* FDreamSFXSoundDocument::PreviewSource(FString& Error) const
{
    auto* Preview = GEditor ? GEditor->GetEditorSubsystem<UDreamSFXPreviewSubsystem>() : nullptr;
    if (Preview)
        if (auto* Cached = Preview->CachedSource(CacheKey)) return Cached;
    auto* Source = DreamSFX::V2::BuildGraphPreview(Graph, Error);
    if (Source && Preview) Preview->CacheSource(CacheKey, Source);
    return Source;
}

UMetaSoundSource* FDreamSFXSoundDocument::SaveAsset(FString& Error, bool bForce, bool* bWritten, bool bPreserveDocument) const
{
    if (!Graph || IsDirty()) { Error = TEXT("Save the instance before building the asset"); return nullptr; }
    if (!Library->AreSourcesCurrent(SelectedId, Dependencies(), Error)) return nullptr;
    const FName ExpectedId(*SelectedId);
    if (Graph->Id != ExpectedId) { Error = TEXT("Compiled sound ID differs from the source declaration"); return nullptr; }
    return DreamSFX::V2::SaveGraphSource(Graph, DreamSFX::V2::GraphPackageName(ExpectedId), Error, bForce, bWritten, bPreserveDocument);
}
