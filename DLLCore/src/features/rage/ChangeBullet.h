#pragma once
#include <Windows.h>

namespace ChangeBullet
{
    inline constexpr unsigned kSnowballDefinitionId = 920582;
    inline constexpr unsigned kSnowballThirdPersonDefinitionId = 920583;

    bool TryInstall();

    bool TryUninstall();

    LONG GetStatus();
} // namespace ChangeBullet
