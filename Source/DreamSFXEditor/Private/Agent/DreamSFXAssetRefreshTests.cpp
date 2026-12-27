#include "DreamSFXGraphPreview.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "DreamSFXGraphAsset.h"
#include "DreamSFXGraphCompiler.h"
#include "DreamSFXSafePaths.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Editor.h"
#include "HAL/FileManager.h"
#include "MetasoundBuilderBase.h"
#include "MetasoundDocumentBuilderRegistry.h"
#include "MetasoundFrontendDocument.h"
#include "MetasoundFrontendDocumentBuilder.h"
#include "MetasoundSource.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Parse.h"
#include "Misc/ScopeExit.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/TopLevelAssetPath.h"

namespace DreamSFX::Agent::RefreshTests
{
    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDreamSFXAssetRefresh, "DreamSFX.Agent.AssetRefresh",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

    bool FDreamSFXAssetRefresh::RunTest(const FString&)
    {
        if (!FParse::Param(FCommandLine::Get(), TEXT("DreamSFXRefreshProbe")))
        {
            AddInfo(TEXT("Asset write probe skipped. Use -DreamSFXRefreshProbe in a test project."));
            return true;
        }

        const FString Id = TEXT("test.refresh.") + FGuid::NewGuid().ToString(EGuidFormats::Digits).ToLower();
        auto Compile = [&](const TCHAR* Duration, const TCHAR* Input)
        {
            const FString Text = FString::Printf(TEXT("sound %s\npreview %s s\ninput %s range 200 800 default 440\n")
                TEXT("voice tone { out=sine(hz=%s) }\nstart { play tone }\noutput tone.out\n"),
                *Id, Duration, Input, Input);
            return V2::FGraphCompiler::Compile(Text).Graph;
        };
        const auto Original = Compile(TEXT(".1"), TEXT("pitch"));
        const auto Compatible = Compile(TEXT(".17"), TEXT("pitch"));
        const auto Renamed = Compile(TEXT(".2"), TEXT("frequency"));
        if (!TestTrue(TEXT("All three sources compile"), Original && Compatible && Renamed)) return false;

        const FString PackageName = V2::GraphPackageName(Original->Id);
        const FString File = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
        auto& Files = IFileManager::Get();
        if (!TestTrue(TEXT("Probe requires an unused, unlinked generated package"),
            IsLocalPath(File, FPaths::ProjectDir()) && !FindPackage(nullptr, *PackageName) &&
            !FPackageName::DoesPackageExist(PackageName) && !Files.FileExists(*File) && !Files.DirectoryExists(*File)))
            return false;

        FString Error;
        bool bWritten = false;
        TStrongObjectPtr<UMetaSoundSource> Hold(V2::SaveGraphSource(Original, PackageName, Error, false, &bWritten, true));
        UMetaSoundSource* Source = Hold.Get();
        if (!Source || !bWritten)
        {
            AddError(TEXT("Could not create the temporary DreamSFX graph. ") + Error);
            return false;
        }
        UPackage* Package = Source->GetPackage();
        auto Document = [Source]() -> const FMetasoundFrontendDocument&
        {
            return static_cast<IMetaSoundDocumentInterface&>(*Source).GetConstDocument();
        };
        auto Read = [&](TArray<uint8>& Bytes)
        {
            return IsLocalPath(File, FPaths::ProjectDir()) && Files.FileSize(*File) > 0 &&
                Files.FileSize(*File) <= (8 << 20) && FFileHelper::LoadFileToArray(Bytes, *File);
        };
        TArray<uint8> Owned;
        FDateTime Stamp;
        auto Remember = [&]()
        {
            Stamp = Files.GetTimeStamp(*File);
            return Read(Owned);
        };
        auto StillOwned = [&]()
        {
            TArray<uint8> Current;
            auto* Editors = GEditor ? GEditor->GetEditorSubsystem<UAssetEditorSubsystem>() : nullptr;
            return (!Editors || !Editors->FindEditorForAsset(Source, false)) &&
                Source->GetPackage() == Package && Package->GetName() == PackageName &&
                Files.GetTimeStamp(*File) == Stamp && Read(Current) && Current == Owned;
        };
        auto& Registry = Metasound::Engine::FDocumentBuilderRegistry::GetChecked();
        ON_SCOPE_EXIT
        {
            // Never clean up by directory or wildcard, and never remove an externally changed file.
            if (!StillOwned() || !Files.Delete(*File, true, false, true))
            {
                AddError(TEXT("Could not safely remove the temporary asset. Check ") + PackageName);
                return;
            }
            Registry.FinishBuilding(Document().RootGraph.Metadata.GetClassName(), FTopLevelAssetPath(Source), true);
            if (Source->IsRegistered()) Source->UnregisterGraphWithFrontend();
            FAssetRegistryModule::AssetDeleted(Source);
            Source->ClearFlags(RF_Public | RF_Standalone);
            Source->Rename(nullptr, GetTransientPackage(), REN_DontCreateRedirectors | REN_NonTransactional);
            Package->SetDirtyFlag(false);
            TestFalse(TEXT("Only the temporary package was removed"), Files.FileExists(*File));
        };
        if (!TestTrue(TEXT("Remember initial file"), Remember())) return false;

        // Reproduce an actual editor modification. Route the left channel through an extra
        // native filter, leaving the other channel and all exposed controls untouched.
        auto& Builder = Registry.FindOrBeginBuilding(*Source);
        const auto& Pages = Document().RootGraph.GetConstGraphPages();
        if (!TestTrue(TEXT("A generated graph has one page"), Pages.Num() == 1)) return false;
        const auto* Player = Pages[0].Nodes.FindByPredicate([&](const auto& Node)
        {
            const auto* Dependency = Builder.GetConstBuilder().FindDependency(Node.ClassID);
            return Dependency && Dependency->Metadata.GetClassName() ==
                FMetasoundFrontendClassName(TEXT("DreamSFX"), TEXT("GraphPlayer"));
        });
        if (!TestNotNull(TEXT("Find the graph player"), Player)) return false;
        EMetaSoundBuilderResult Status;
        auto Succeeded = [&] { return Status == EMetaSoundBuilderResult::Succeeded; };
        const auto Left = Builder.FindNodeOutputByName(FMetaSoundNodeHandle(Player->GetID()), TEXT("Out Left"), Status);
        if (!TestTrue(TEXT("Find the left output"), Succeeded())) return false;
        const auto* Wire = Pages[0].Edges.FindByPredicate([&](const auto& Edge)
        {
            return Edge.FromNodeID == Left.NodeID && Edge.FromVertexID == Left.VertexID;
        });
        if (!TestNotNull(TEXT("Find the original connection"), Wire)) return false;
        const FMetaSoundBuilderNodeInputHandle Target(Wire->ToNodeID, Wire->ToVertexID);
        const auto Filter = Builder.AddNodeByClassName({TEXT("UE"), TEXT("One-Pole Low Pass Filter"), TEXT("Audio")}, Status, 1);
        if (!TestTrue(TEXT("Insert a native filter"), Succeeded())) return false;
        const auto In = Builder.FindNodeInputByName(Filter, TEXT("In"), Status);
        if (!TestTrue(TEXT("Filter input"), Succeeded())) return false;
        const auto Out = Builder.FindNodeOutputByName(Filter, TEXT("Out"), Status);
        if (!TestTrue(TEXT("Filter output"), Succeeded())) return false;
        Builder.DisconnectNodes(Left, Target, Status);
        if (!TestTrue(TEXT("Disconnect the original wire"), Succeeded())) return false;
        Builder.ConnectNodes(Left, In, Status);
        if (!TestTrue(TEXT("Connect the filter input"), Succeeded())) return false;
        Builder.ConnectNodes(Out, Target, Status);
        if (!TestTrue(TEXT("Connect the filter output"), Succeeded())) return false;

        Source->ConformObjectToDocument();
        Source->RebuildReferencedAssetClasses();
        Registry.FinishBuilding(Document().RootGraph.Metadata.GetClassName(), FTopLevelAssetPath(Source));
        FSavePackageArgs Options;
        Options.TopLevelFlags = RF_Public | RF_Standalone;
        if (!TestTrue(TEXT("Save the edited canvas"), StillOwned() && UPackage::SavePackage(Package, Source, *File, Options) &&
            Remember() && !Package->IsDirty())) return false;
        TArray<FGuid> SavedNodes;
        for (const auto& Node : Document().RootGraph.GetConstGraphPages()[0].Nodes) SavedNodes.Add(Node.GetID());
        const auto SavedEdges = Document().RootGraph.GetConstGraphPages()[0].Edges;
        const FMetasoundFrontendEdge First{Left.NodeID, Left.VertexID, In.NodeID, In.VertexID};
        const FMetasoundFrontendEdge Second{Out.NodeID, Out.VertexID, Target.NodeID, Target.VertexID};
        if (!TestTrue(TEXT("Both manual connections were saved"), SavedEdges.Contains(First) && SavedEdges.Contains(Second)))
            return false;
        auto CanvasUnchanged = [&]()
        {
            const auto& Current = Document().RootGraph.GetConstGraphPages();
            if (Current.Num() != 1 || Current[0].Nodes.Num() != SavedNodes.Num() || Current[0].Edges != SavedEdges) return false;
            for (const auto& Node : Current[0].Nodes)
                if (!SavedNodes.Contains(Node.GetID())) return false;
            return true;
        };

        const auto EditedBytes = Owned;
        if (!TestTrue(TEXT("Owned file before refresh"), StillOwned())) return false;
        const auto* Updated = V2::SaveGraphSource(Compatible, PackageName, Error, false, &bWritten, true);
        if (!TestTrue(TEXT("A compatible change updates the original asset"), Updated == Source && bWritten && Remember()))
        {
            AddError(Error);
            return false;
        }
        const auto* Data = FindObject<UDreamSFXGraphAsset>(Source, TEXT("DreamSFXGraph"));
        if (!TestTrue(TEXT("New embedded program persisted with the existing canvas"),
            Owned != EditedBytes && Data && Data->GetGraph() == Compatible && CanvasUnchanged() && !Package->IsDirty()))
            return false;

        Error.Reset();
        const auto* Rejected = V2::SaveGraphSource(Renamed, PackageName, Error, false, &bWritten, true);
        TestTrue(TEXT("Renaming an input while keeping pin count is explicitly refused"),
            !Rejected && !bWritten && !Error.IsEmpty());
        TestTrue(TEXT("Refusal preserves file bytes, modification time, node GUIDs, wiring and program"),
            StillOwned() && CanvasUnchanged() && Data->GetGraph() == Compatible && !Package->IsDirty());
        AddInfo(FString::Printf(TEXT("DSFX_REFRESH nodes=%d edges=%d bytes=%d refused=%s"),
            SavedNodes.Num(), SavedEdges.Num(), Owned.Num(), *Error));
        return !HasAnyErrors();
    }
}
#endif
