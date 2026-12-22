#pragma once
#include "features/visuals/ESP.h"

// Ordinary multiplayer IDs from manager+[1F18,1F20), joined to the roster by
// playerId; includes nickname/dogTag without invoking native game functions.
// HP remains encoded; actualHP exposes decoded health. Unknown metadata is flagged.
enum PlayerQueryNeeds : unsigned
{
    PlayerNeedNickname = 1u << 0,
    PlayerNeedDogTag = 1u << 1,
    PlayerNeedBones = 1u << 2,
    PlayerNeedAll = PlayerNeedNickname | PlayerNeedDogTag | PlayerNeedBones
};

// A driver scope shares only lightweight base fields on its owning thread.
// Every new scope is a new epoch; standalone/other-thread calls always read fresh.
uint64_t BeginPlayerReadBatch();

void EndPlayerReadBatch(uint64_t batch);

class PlayerReadBatchScope
{
    uint64_t batch;

public:
    PlayerReadBatchScope() : batch(BeginPlayerReadBatch())
    {
    }

    ~PlayerReadBatchScope()
    {
        EndPlayerReadBatch(batch);
    }

    PlayerReadBatchScope(const PlayerReadBatchScope &) = delete;

    PlayerReadBatchScope &operator=(const PlayerReadBatchScope &) = delete;
};

int GetPlayers(PlayerInfo *out, int maxCount, unsigned needs = PlayerNeedAll);

// Feature-local collection context. HP stays encoded (stored value = HP+34)
// so existing aim checks (>34) and the ESP-only decode do not diverge.
struct PlayerQueryContext
{
    bool campaign = false;
    uintptr_t localActor = 0x00;
    uint32_t localTeam = 0x00;
    float localPosition[3] = {};
};

// Routes ESP/Aimbot/SilentAimbot independently of the ESP enable flag.
// healthScales, when supplied, must have at least maxCount elements.
int GetFeaturePlayers(PlayerInfo *out, int maxCount, PlayerQueryContext &context,
                      float *healthScales = nullptr,
                      unsigned needs = PlayerNeedAll);

bool IsFeaturePlayerAlive(const PlayerInfo &player);

// Silent-only collection includes native special hostile actors outside the AI
// registry (e.g. Mr. Peachy). ESP/Aimbot keep GetFeaturePlayers unchanged.
int GetSilentTargetPlayers(PlayerInfo *out, int maxCount, PlayerQueryContext &context,
                           unsigned needs = PlayerNeedBones);

// World position of any game object (same physics/AABB/transform rules as players);
// plain memory reads only. position must hold 3 floats.
bool ReadGameObjectPosition(uintptr_t object, float *position);
