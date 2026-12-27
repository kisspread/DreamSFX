#include "DreamSFXSafePaths.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "DreamSFXSoundDocument.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/Paths.h"
#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#elif PLATFORM_UNIX || PLATFORM_MAC
#include <unistd.h>
#endif

namespace DreamSFX::Agent::SourceTests
{
    namespace
    {
        const FString Source = TEXT("sound test.local\npreview .1 s\ninput pitch range 200 800 default 440\n")
            TEXT("voice tone { out=sine(hz=pitch) }\nstart { play tone }\noutput tone.out\n");

        struct FTestFiles
        {
            FString Root = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("DreamSFX/Tests") /
                FGuid::NewGuid().ToString(EGuidFormats::Digits));
            FString Library = Root / TEXT("Custom Source");
            FString Project = Root / TEXT("Project");
            FString Original = Library / TEXT("UI/parent.dsfx");
            FString Copy = Project / TEXT("Definitions/UI/parent.dsfx");
            FString Child = Project / TEXT("Instances/test.child.instance.dsfx");

            bool Write(const FString& Path, const FString& Text)
            {
                return IsLocalPath(Path, Root) && IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true) &&
                    FFileHelper::SaveStringToFile(Text, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
            }

            ~FTestFiles()
            {
                auto& Files = IFileManager::Get();
                for (const auto& Path : {Original, Copy, Child, Library / TEXT("large.dsfx"), Project / TEXT("external.dsfx")})
                    if (IsLocalPath(Path, Root)) Files.Delete(*Path, false, false, true);
                for (const auto& Path : {FPaths::GetPath(Original), FPaths::GetPath(Copy), Project / TEXT("Definitions"),
                    FPaths::GetPath(Child), Library, Project, Root})
                    if (IsLocalPath(Path, Root)) Files.DeleteDirectory(*Path, false, false);
            }
        };
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDreamSFXLocalLibrary, "DreamSFX.Agent.SafeSourceLibrary",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

    bool FDreamSFXLocalLibrary::RunTest(const FString&)
    {
        FTestFiles Files;
        TestTrue(TEXT("Allow a local target before parent directories exist"), IsLocalPath(Files.Child, Files.Project));
        TestFalse(TEXT("Reject siblings sharing the prefix"), IsLocalPath(Files.Project + TEXT("2/a.dsfx"), Files.Project));
        TestFalse(TEXT("Reject traversal"), IsLocalPath(Files.Project / TEXT("../outside.dsfx"), Files.Project));
        TestFalse(TEXT("Reject empty roots"), IsLocalPath(Files.Child, FString()));
        if (!TestTrue(TEXT("Create source in custom absolute library"), Files.Write(Files.Original, Source))) return false;
        TestFalse(TEXT("A regular file cannot be a parent"), IsLocalPath(Files.Original / TEXT("bad"), Files.Library));
        const FString Large = Files.Library / TEXT("large.dsfx");
        if (!TestTrue(TEXT("Create oversized fixture"), Files.Write(Large, FString::ChrN(4 * 1024 * 1024 + 1, TCHAR('x')))))
            return false;
        TArray<FDreamSFXSourceDiagnostic> Diagnostics;
        FDreamSFXLibrarySnapshot Library;
        TestFalse(TEXT("Reject an oversized source before reading"), Library.Load(Files.Library, &Diagnostics));
        TestTrue(TEXT("Still index unrelated valid files"), Library.Find(TEXT("test.local")) && Library.Entries.Num() == 1);
        TestTrue(TEXT("Bounded read diagnostic"), Diagnostics.Num() == 1 &&
            Diagnostics[0].Code == TEXT("DSFX220") && Diagnostics[0].Message.Contains(TEXT("4 MiB")));
        return !HasAnyErrors();
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDreamSFXPreflightInstance, "DreamSFX.Agent.InstancePreflight",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

    bool FDreamSFXPreflightInstance::RunTest(const FString&)
    {
        FTestFiles Files;
        FDreamSFXSoundDocument Doc;
        FString Error;
        TArray<FString> Created;
        TMap<FName, double> Values;
        Values.Add(TEXT("pitch"), 550.);
        if (!TestTrue(TEXT("Load a definition with an existing bind"), Files.Write(Files.Original, Source + TEXT("bind pitch = 500\n")) &&
            Doc.Load(Files.Library, TEXT("test.local"), Error))) return false;
        TestFalse(TEXT("Repeated bind fails before publishing"), Doc.CreateProjectInstance(
            Files.Project, TEXT("test.child"), Error, Values, &Created));
        TestTrue(TEXT("Neither file left on a failed compile"), Created.IsEmpty() &&
            !FPaths::FileExists(Files.Copy) && !FPaths::FileExists(Files.Child));
        TestFalse(TEXT("NAME_None is not a sound ID"), Doc.CreateProjectInstance(Files.Project, TEXT("none"), Error));
        TestEqual(TEXT("Source document unchanged"), Doc.Id(), FString(TEXT("test.local")));
        if (!TestTrue(TEXT("Load unbound definition"), Files.Write(Files.Original, Source) &&
            Doc.Load(Files.Library, TEXT("test.local"), Error))) return false;
        if (!TestTrue(TEXT("Publish definition and instance"), Doc.CreateProjectInstance(
            Files.Project, TEXT("test.child"), Error, Values, &Created)))
        {
            AddError(Error);
            return false;
        }
        TestTrue(TEXT("Both writes reported"), Created.Num() == 2 && Created.Contains(Files.Copy) && Created.Contains(Files.Child));
        FDreamSFXSoundDocument Reloaded;
        TestTrue(TEXT("The published pair reloads with its override"), Reloaded.Load(Files.Project, TEXT("test.child"), Error) &&
            Reloaded.GetGraph()->Inputs.Num() == 1 && Reloaded.GetGraph()->Inputs[0].Default == 550.);
        TestFalse(TEXT("Existing instance cannot be overwritten"), Doc.CreateProjectInstance(Files.Project, TEXT("test.child"), Error));
        return !HasAnyErrors();
    }

    IMPLEMENT_SIMPLE_AUTOMATION_TEST(FDreamSFXLinkPolicy, "DreamSFX.Agent.LinkedLibrary",
        EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

    bool FDreamSFXLinkPolicy::RunTest(const FString&)
    {
        FTestFiles Files;
        if (!Files.Write(Files.Original, Source) ||
            !Files.Write(Files.Project / TEXT("external.dsfx"), Source)) return false;
        const FString Link = Files.Library / TEXT("Instances");
        bool bCreated = false;
#if PLATFORM_WINDOWS
        FString NativeLink = Link, NativeTarget = Files.Project;
        FPaths::MakePlatformFilename(NativeLink);
        FPaths::MakePlatformFilename(NativeTarget);
        bCreated = ::CreateSymbolicLinkW(*NativeLink, *NativeTarget, SYMBOLIC_LINK_FLAG_DIRECTORY |
            SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != 0;
#elif PLATFORM_UNIX || PLATFORM_MAC
        bCreated = ::symlink(TCHAR_TO_UTF8(*Files.Project), TCHAR_TO_UTF8(*Link)) == 0;
#endif
        if (!bCreated)
        {
            AddInfo(TEXT("This account cannot create a directory symlink. Physical link fixture skipped."));
            return true;
        }
        TestFalse(TEXT("Reject a missing child of a linked parent"), IsLocalPath(Link / TEXT("new.dsfx"), Files.Library));
        TestFalse(TEXT("Reject a linked library root"), IsLocalPath(Link, Link));
        FDreamSFXSoundDocument Doc;
        FString Error;
        const bool bLoaded = Doc.Load(Files.Library, TEXT("test.local"), Error);
        TestTrue(TEXT("Skip the linked tree, including its duplicate sound ID"), bLoaded);
        if (bLoaded) TestFalse(TEXT("No publication through the link"),
            Doc.CreateProjectInstance(Files.Library, TEXT("test.child"), Error));
        const FString Unexpected = Files.Project / TEXT("test.child.instance.dsfx");
        TestFalse(TEXT("Outside folder unchanged"), FPaths::FileExists(Unexpected));
#if PLATFORM_WINDOWS
        ::RemoveDirectoryW(*NativeLink);
#elif PLATFORM_UNIX || PLATFORM_MAC
        ::unlink(TCHAR_TO_UTF8(*Link));
#endif
        if (IsLocalPath(Unexpected, Files.Root)) IFileManager::Get().Delete(*Unexpected, false, false, true);
        return !HasAnyErrors();
    }
}
#endif
