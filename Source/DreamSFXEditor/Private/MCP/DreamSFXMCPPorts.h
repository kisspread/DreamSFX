#pragma once

#include "CoreMinimal.h"

namespace DreamSFX::MCP
{
    /** A sibling HTTP router wins over starting a new listener. Only the OS selects fallback ports. */
    inline int32 ChooseListener(int32 First, TConstArrayView<int32> Shared,
        TFunctionRef<int32(int32)> Available, TFunctionRef<bool(int32)> Bind)
    {
        for (const int32 Port : Shared)
            if (Port > 0 && Port <= 65535 && Bind(Port)) return Port;
        for (int32 Port = First; Port <= 65535 && Port < First + 16; ++Port)
            if (!Shared.Contains(Port) && Available(Port) == Port && Bind(Port)) return Port;

        // Port 0 requests an ephemeral loopback port. Closing the temporary socket and opening
        // HTTPServer is not atomic, so allow two retries if another process took that port.
        for (int32 Attempt = 0; Attempt < 3; ++Attempt)
        {
            const int32 Port = Available(0);
            if (Port > 0 && Port <= 65535 && Bind(Port)) return Port;
        }
        return 0;
    }
}
