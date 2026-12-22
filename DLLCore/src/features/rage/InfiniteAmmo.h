#pragma once

namespace InfiniteAmmo
{
    // 无限子弹：切断 type 42/43 射击消息的上报（本地开火不通知服务器，
    // 服务器无从计数弹药预算 / 检测射速 → 不断线），并每帧回填本地弹药（写加密
    // 值保持不空）。
    bool TryInstall(); // Internal confirmed result; desired UI state is separate.
    bool TryUninstall(); // Failed restoration retains ownership for retry.
    void Install(); // hook 两个射击消息发送函数，入口直接 ret
    void Uninstall(); // 还原
    void Run(); // 每帧弹药回填（CryptAmmo 写加密值）
} // namespace InfiniteAmmo
