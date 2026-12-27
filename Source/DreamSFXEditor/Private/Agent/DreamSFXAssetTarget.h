#pragma once

#include "Agent/DreamSFXAgentInternal.h"
#include "DreamSFXSafePaths.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "HAL/FileManager.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

namespace DreamSFX::Agent
{
    struct FGeneratedTarget
    {
        FString Path, File;
        FName Name;
        UPackage* Package = nullptr;
        UObject* Existing = nullptr;

        bool Prepare(const FString& NewPath, FAgentReply& Out)
        {
            Path = NewPath;
            FString Error;
            if (!AssetAvailableForWrite(Path, Error)) { Out.Fail(TEXT("DSFX306"), Error); return false; }
            Name = FName(*FPackageName::GetLongPackageAssetName(Path));
            File = FPackageName::LongPackageNameToFilename(Path, FPackageName::GetAssetPackageExtension());
            if (!IsLocalPath(File, FPaths::ProjectDir()))
            {
                Out.Fail(TEXT("DSFX311"), TEXT("Generated assets require a local project path without linked folders."));
                return false;
            }
            if (!IFileManager::Get().MakeDirectory(*FPaths::GetPath(File), true))
            {
                Out.Fail(TEXT("DSFX311"), TEXT("Cannot create the generated asset directory."));
                return false;
            }
            const bool bExists = FPackageName::DoesPackageExist(Path);
            Package = CreatePackage(*Path);
            if (!Package) { Out.Fail(TEXT("DSFX311"), TEXT("Cannot open the target package.")); return false; }
            if (bExists) Package->FullyLoad();
            Existing = FindObject<UObject>(Package, *Name.ToString());
            if (bExists != (Existing != nullptr))
            {
                Out.Fail(TEXT("DSFX311"), TEXT("An unsaved or unrecognized package occupies the output path."));
                return false;
            }
            return true;
        }

        bool Save(UObject* Asset, FAgentReply& Out) const
        {
            FSavePackageArgs Options;
            Options.TopLevelFlags = RF_Public | RF_Standalone;
            const bool bLocal = IsLocalPath(File, FPaths::ProjectDir());
            if (!bLocal || !UPackage::SavePackage(Package, Asset, *File, Options))
            {
                if (!bLocal) Out.Fail(TEXT("DSFX311"), TEXT("Generated asset path became unsafe before saving."));
                else Out.Fail(TEXT("DSFX312"), TEXT("Cannot save ") + Path, TEXT("engine-error"));
                if (!Existing)
                {
                    Asset->ClearFlags(RF_Public | RF_Standalone);
                    Asset->Rename(nullptr, GetTransientPackage(), REN_DontCreateRedirectors | REN_NonTransactional);
                }
                return false;
            }
            if (!Existing) FAssetRegistryModule::AssetCreated(Asset);
            Out.Written(Asset->GetPathName(), Existing ? TEXT("saved") : TEXT("created"));
            return true;
        }
    };
}
