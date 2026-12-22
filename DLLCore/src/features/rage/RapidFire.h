#pragma once
#include <Windows.h>

namespace RapidFire
{
    void Install();

    void Uninstall();
} // namespace RapidFire

// 自定义射速：独立线程轮询动画状态，射击时重置并等待自定义间隔（线程版）。
namespace CustomFireRate
{
    extern volatile LONG g_fireDelayMs; // 射击间隔（毫秒），默认 300，菜单可调
    void Install();

    void Uninstall();

    bool StopAndJoin();
} // namespace CustomFireRate
