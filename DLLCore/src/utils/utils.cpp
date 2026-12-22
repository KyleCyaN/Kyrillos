#include "utils.h"
#include "../../include/imgui/imgui.h"
#include "../features.h"
#include "../memory.h"
#include "../menu.h"
#include "shared.h"
#include <math.h>

float ViewMatrix[16];

bool GetViewMatrix()
{
    uintptr_t addr = Memory::ResolveAddress(VIEW_MATRIX_EXPR);
    if (!addr)
        return false;
    return Memory::ReadMemoryBlock(addr, ViewMatrix, 64) == 64;
}

bool WorldToScreen(float x, float y, float z, float &sx, float &sy)
{
    float w;
    return WorldToScreenEx(x, y, z, sx, sy, w);
}

bool WorldToScreenEx(float x, float y, float z, float &sx, float &sy,
                     float &w)
{
    w = ViewMatrix[3] * x + ViewMatrix[7] * y + ViewMatrix[11] * z +
        ViewMatrix[15];
    if (w < 0.01f)
        return false;

    const float cx = ViewMatrix[0] * x + ViewMatrix[4] * y + ViewMatrix[8] * z +
                     ViewMatrix[12];
    const float cy = ViewMatrix[1] * x + ViewMatrix[5] * y + ViewMatrix[9] * z +
                     ViewMatrix[13];

    const ImGuiIO &io = ImGui::GetIO();
    sx = (io.DisplaySize.x * 0.5f) * (1.0f + cx / w);
    sy = (io.DisplaySize.y * 0.5f) * (1.0f - cy / w);
    return true;
}

float CalculateDistance(float x1, float y1, float z1, float x2, float y2,
                        float z2)
{
    const float dx = x2 - x1;
    const float dy = y2 - y1;
    const float dz = z2 - z1;
    return sqrtf(dx * dx + dy * dy + dz * dz);
}

bool GetPlayerHeadBone(const PlayerInfo &player, BoneInfo &outHead)
{
    for (int j = 0; j < player.boneCount; j++)
    {
        if (strcmp(player.bones[j].boneName, "Bip01_Head") == 0)
        {
            outHead = player.bones[j];
            return true;
        }
    }
    return false;
}

bool IsAimingDownSight()
{
    // The UWP sandbox blocks GetAsyncKeyState inside the DLL, and the game's
    // internal mouse-event field (MOUSE_RIGHT_BUTTON_STATUS_EXPR) proved
    // unreliable (transient/event-like rather than a held state), causing the
    // aimbot to miss lockable targets.  Instead, read the aim-key state that the
    // injector publishes into shared memory.  In hold mode we read the raw held
    // level (aimKeyDown); in toggle mode we read the latched active state
    // (aimKeyActive).
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
    {
        return (ms->aimKeyMode != 0)
                   ? (ms->aimKeyActive != 0)
                   : (ms->aimKeyDown != 0);
    }
    return false;
}

float GetRealFOV()
{
    if (const auto gameBase = Memory::GetModuleBase(GAME_MODULE); !gameBase)
        return 0.0f;

    const uintptr_t fovPtr = Memory::ResolveAddress(FOV);
    if (!fovPtr)
        return 0.0f;

    if (float fov = 0.0f; Memory::SafeReadFloat(fovPtr, fov))
    {
        const double halfAngleRad = atan(1.0 / fov);
        return static_cast<float>(2.0 * halfAngleRad * (180.0 / PI));
    }
    return 0.0f;
}

float NormalizeAngle(float a)
{
    a = fmodf(a, 360.0f);
    if (a < 0.0f)
        a += 360.0f;
    return a;
}
