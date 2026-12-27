#pragma once

#include "CoreMinimal.h"

class FJsonObject;

namespace DreamSFX::MCP
{
    /** Called by the editor module, including during commandlet startup and shutdown. */
    void Startup();
    void Shutdown();
    bool IsHost();
    bool IsRunning();
    bool AnyEndpointBusy();

    /** The same argument checks for HTTP, CLI and scenario files. Does not start a listener. */
    bool Validate(const FString& Action, const TSharedRef<FJsonObject>& Args, FString& Error);
}
