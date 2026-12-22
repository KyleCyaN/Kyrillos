#include "FlyHack.h"
#include "memory.h"
#include "menu.h"
#include "shared.h"
#include <Windows.h>
#include <float.h>

#include "features.h"

bool FlyHack::isEnabled = false;
float FlyHack::step = 1.0f;

static constexpr uint32_t kFlyInterval = 80;
static constexpr float kGravityZero = 0.0f;
static constexpr float kGravityNormal = -9.8f;

static uint64_t g_lastStep = 0;

static bool ResolveEntityZ(uintptr_t &entityZ)
{
    const uintptr_t lpBase = Memory::ResolveAddress(LOCAL_PLAYER_BASE);
    if (!lpBase)
        return false;
    uintptr_t lb = 0, o308 = 0, entity = 0;
    if (!Memory::SafeReadPtr(lpBase, lb) || !lb)
        return false;
    if (!Memory::SafeReadPtr(lb + 0x308, o308) || !o308)
        return false;
    if (!Memory::SafeReadPtr(o308 + 0x90, entity) || !entity)
        return false;
    entityZ = entity + 0x60;
    return true;
}

static bool ResolveMover(uintptr_t &ground, uintptr_t &gravity)
{
    const uintptr_t moverBase = Memory::ResolveAddress(MOVER_BASE);
    if (!moverBase)
        return false;
    // 链：MOVER_BASE -> +0x128 -> [0] -> [0]：
    //   mb    = [MOVER_BASE]
    //   o128  = [mb + 0x128]
    //   mover = [o128]
    uintptr_t mb = 0, o128 = 0, mover = 0;
    if (!Memory::SafeReadPtr(moverBase, mb) || !mb)
        return false;
    if (!Memory::SafeReadPtr(mb + 0x128, o128) || !o128)
        return false;
    if (!Memory::SafeReadPtr(o128, mover) || !mover)
        return false;
    ground = mover + 0xD4;
    gravity = mover + 0x148;
    return true;
}

void FlyHack::Install()
{
    g_lastStep = 0;
}

bool FlyHack::Run()
{
    uintptr_t entityZ = 0;
    uintptr_t ground = 0, gravity = 0;
    if (!ResolveEntityZ(entityZ) || !ResolveMover(ground, gravity))
        return false;

    bool up = false, down = false;
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
    {
        up = (ms->flyUpKeyDown != 0);
        down = (ms->flyDownKeyDown != 0);
    }

    const bool groundWritten = Memory::WriteByte(ground, 0);
    const bool gravityWritten = Memory::WriteFloat(gravity, kGravityZero);
    if (!groundWritten || !gravityWritten)return false;

    if (up == down)
        return true;

    const uint64_t now = GetTickCount64();
    if (now - g_lastStep < kFlyInterval)
        return true;

    // Independent vertical displacement configured by the FlyHack slider.
    const float displacement = FlyHack::step;
    if (!(displacement > 0.0f && displacement <= FLT_MAX))
        return false;

    float z = 0.0f;
    if (!Memory::SafeReadFloat(entityZ, z))
        return false;

    z += up ? displacement : -displacement;
    if (!(z >= -FLT_MAX && z <= FLT_MAX))
        return false;
    if (!Memory::WriteFloat(entityZ, z))return false;
    g_lastStep = now;
    return true;
}

void FlyHack::Uninstall()
{
    uintptr_t ground = 0, gravity = 0;
    if (ResolveMover(ground, gravity))
        Memory::WriteFloat(gravity, kGravityNormal);
    g_lastStep = 0;
}
