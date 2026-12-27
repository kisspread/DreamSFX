#pragma once

#include "CoreMinimal.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/Paths.h"

#if PLATFORM_UNIX || PLATFORM_MAC
#include <cerrno>
#include <sys/stat.h>
#endif

namespace DreamSFX::Agent
{
    namespace LocalFiles
    {
        inline bool IsLink(const FString& Path)
        {
            if (FPlatformFileManager::Get().GetPlatformFile().IsSymlink(*Path) == ESymlinkResult::Symlink)
                return true;
#if PLATFORM_UNIX || PLATFORM_MAC
            // Some platform files use stat(), which follows a link. Inspect the entry
            // itself too, including dangling links, before allowing a new target.
            struct stat Entry;
            if (::lstat(TCHAR_TO_UTF8(*Path), &Entry) == 0) return S_ISLNK(Entry.st_mode);
            return errno != ENOENT;
#else
            return false;
#endif
        }

        inline FString Absolute(const FString& Path)
        {
            FString Full = FPaths::ConvertRelativePathToFull(Path);
            FPaths::NormalizeFilename(Full);
            while (Full.Len() > 1 && Full.EndsWith(TEXT("/")) && !Full.EndsWith(TEXT(":/")))
                Full.LeftChopInline(1);
            return Full;
        }
    }

    /** An existing or future physical path, including Root itself. A custom source
     * library can live outside the project. A project subfolder cannot hide a linked
     * ancestor between ProjectDir and that subfolder. Recheck at publication time. */
    inline bool IsLocalPath(const FString& File, const FString& Root)
    {
        if (File.IsEmpty() || Root.IsEmpty()) return false;
        const FString Full = LocalFiles::Absolute(File);
        const FString Base = LocalFiles::Absolute(Root);
        if (Base.IsEmpty() || Full.IsEmpty() || !FPaths::IsUnderDirectory(Full, Base)) return false;

        const FString Project = LocalFiles::Absolute(FPaths::ProjectDir());
        FString Path = FPaths::IsUnderDirectory(Base, Project) ? Project : Base;
        if (LocalFiles::IsLink(Path) || FPaths::FileExists(Path)) return false;
        TArray<FString> Parts;
        Full.Mid(Path.Len()).ParseIntoArray(Parts, TEXT("/"), true);
        for (int32 Index = 0; Index < Parts.Num(); ++Index)
        {
            const FString& Part = Parts[Index];
            if (Part == TEXT(".") || Part == TEXT("..")) return false;
#if PLATFORM_WINDOWS
            if (Part.Contains(TEXT(":")) || Part.EndsWith(TEXT(".")) || Part.EndsWith(TEXT(" "))) return false;
#endif
            Path /= Part;
            if (LocalFiles::IsLink(Path) || (Index + 1 < Parts.Num() && FPaths::FileExists(Path))) return false;
        }
        return true;
    }
}
