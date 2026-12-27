#include "MCP/DreamSFXHostCommandlet.h"
#include "MCP/DreamSFXMCP.h"

#include "AssetCompilingManager.h"
#include "HAL/PlatformProcess.h"
#include "Misc/App.h"
#include "Misc/CoreDelegates.h"
#include "Misc/OutputDeviceRedirector.h"
#include "UObject/GarbageCollection.h"
#include "UObject/UObjectGlobals.h"

UDreamSFXHostCommandlet::UDreamSFXHostCommandlet()
{
    IsEditor = true;
    IsServer = IsClient = false;
    LogToConsole = true;
}

int32 UDreamSFXHostCommandlet::Main(const FString&)
{
    using namespace DreamSFX::MCP;
    if (!DreamSFX::MCP::IsRunning())
    {
        UE_LOG(LogTemp, Error, TEXT("DreamSFXHost requires the DreamSFX endpoint. Check startup logs and -NoDreamMCP."));
        return 1;
    }

    // The first installed Dream host drives all sibling endpoints in this process.
    double Last = FPlatformTime::Seconds();
    double CollectAfter = 0.;
    while (!IsEngineExitRequested())
    {
        const double Now = FPlatformTime::Seconds();
        FApp::SetCurrentTime(Now);
        CommandletHelpers::TickEngine(nullptr, FMath::Clamp(Now - Last, 0., 1.));
        Last = Now;
        FAssetCompilingManager::Get().ProcessAsyncTasks(true);
        GLog->FlushThreadedLogs();

        const bool bBusy = AnyEndpointBusy();
        if (bBusy) CollectAfter = Now + 2.;
        else if (CollectAfter > 0. && Now >= CollectAfter)
        {
            CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
            CollectAfter = 0.;
        }
        FPlatformProcess::Sleep(bBusy ? 0.f : .008f);
    }
    Shutdown();
    return 0;
}
