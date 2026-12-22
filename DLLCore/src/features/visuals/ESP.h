#pragma once
#include <stdint.h>
#include <string.h>

struct PointerChainStep
{
    int step;
    char description[64];
    uintptr_t address;
    char valueStr[32];

    PointerChainStep() : step(0), address(0)
    {
        description[0] = '\0';
        valueStr[0] = '\0';
    }

    PointerChainStep(int s, const char *desc, uintptr_t addr,
                     const char *val = "")
        : step(s), address(addr)
    {
        if (desc)
        {
            strncpy_s(description, sizeof(description), desc, _TRUNCATE);
        } else
        {
            description[0] = '\0';
        }
        if (val)
        {
            strncpy_s(valueStr, sizeof(valueStr), val, _TRUNCATE);
        } else
        {
            valueStr[0] = '\0';
        }
    }
};

struct BoneInfo
{
    float x{}, y{}, z{};
    float curX{}, curY{}, curZ{};
    float screenX = 0.0f, screenY = 0.0f;
    bool isOnScreen = false;
    uintptr_t nodeAddress = 0;
    uintptr_t collisionObject = 0;
    char boneName[32];
    int boneId = -1;
    char pointerChainStr[256];
    uintptr_t ownerPlayerAddr = 0;
    PointerChainStep pointerChain[24];
    int pointerChainCount = 0;
};

struct PlayerInfo
{
    float X{}, Y{}, Z{};
    float HP{}; // Encoded collection value (actual HP + 34), preserved for consumers.
    float actualHP{}; // Decoded native health; not automatically a percentage.
    int playerId = -1; // Multiplayer network ID (+94); -1 for campaign NPCs.
    uint32_t entityId = 0; // Actor entity ID (+98), distinct from playerId.
    uint32_t deploymentState = 0; // Native +738 state, not a standalone alive flag.
    bool connectionKnown = false;
    bool connected = false;
    bool nicknameKnown = false;
    char nickname[64] = {};
    bool dogTagKnown = false;
    bool dogTagTruncated = false;
    char dogTag[128] = {}; // Native UI representation, copied/decoded from SSO16.
    float distance = 0.0f;
    bool isValid = false;
    uint32_t Team = 0;
    bool nativeHostileOverride = false; // Hostile whatever the team: Silent native +18/+50/+54 exception, or a multiplayer zombie.
    float headX{}, headY{}, headZ{};
    bool hasHeadBone = false;
    uintptr_t addr_playerCompPtr = 0;
    uintptr_t addr_tempPtr1 = 0;
    uintptr_t addr_PosX = 0;
    uintptr_t addr_PosY = 0;
    uintptr_t addr_PosZ = 0;
    uintptr_t addr_HP = 0;
    BoneInfo bones[24];
    int boneCount = 0;
    char displayName[64] = {};
    int playerIndex = -1;
};

extern float LocalPlayerPosition[3];

// Legacy bounded cache of collected multiplayer players. Count is capped to
// the 32-entry capacity; the GetPlayers output can contain more entries.
extern uintptr_t g_allPlayerActiveAddrs[32];
extern uint32_t g_allPlayerActiveTeams[32];
extern int g_allPlayerActiveCount;

namespace ESP
{
    void Render();
}
