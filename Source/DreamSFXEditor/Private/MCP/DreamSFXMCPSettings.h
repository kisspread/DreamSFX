#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "DreamSFXMCPSettings.generated.h"

/** Per-project settings for the editor bridge. Explicit DreamMCP hosts use -NoDreamMCP. */
UCLASS(config=Editor, defaultconfig, meta=(DisplayName="DreamSFX"))
class UDreamSFXMCPSettings final : public UDeveloperSettings
{
    GENERATED_BODY()
public:
    FName GetCategoryName() const override { return TEXT("Plugins"); }

    /** Serve dream_sfx on a token-protected loopback endpoint. Restart the editor after changing this setting. */
    UPROPERTY(EditAnywhere, Config, Category="DreamMCP", meta=(DisplayName="Enable DreamMCP in the editor", ConfigRestartRequired=true))
    bool bEnableMCP = true;
};
