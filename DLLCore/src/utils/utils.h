#pragma once
#include "features/visuals/ESP.h"

extern float ViewMatrix[16];
constexpr float PI = 3.14159265358979323846f;

bool GetViewMatrix();

bool WorldToScreen(float x, float y, float z, float &sx, float &sy);

// 带 w 分量的投影：用于真 3D 方框做相机后方/背面判定。
bool WorldToScreenEx(float x, float y, float z, float &sx, float &sy, float &w);

float CalculateDistance(float x1, float y1, float z1, float x2, float y2,
                        float z2);

bool GetPlayerHeadBone(const PlayerInfo &player, BoneInfo &outHead);

bool IsAimingDownSight();

float GetRealFOV();

float NormalizeAngle(float angle);
