#pragma once

// NoPump — 无需拉栓（已禁用）。
//
// 原「清字符串」方案会导致频繁 use-after-free 崩溃（详见 NoPump.cpp 顶部注释），
// PC 版无法安全照搬 iOS 脚本的清字符串做法，故本 feature 已停用。
//
// 接口保留：Install/Uninstall/Run 均为空操作，不写任何游戏内存。
// 后续如需恢复「无需拉栓」功能，应改用非破坏性方案（如 hook 动画时长），
// 而非扫描堆内存清零字符串。
namespace NoPump
{
    extern bool isEnabled;

    void Install();

    void Uninstall();

    bool Run();
} // namespace NoPump
