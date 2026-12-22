#pragma once

namespace ObstacleDetection
{
    void Install();

    void Uninstall();

    bool HasLineOfSight(const float from[3], const float to[3]);
}
