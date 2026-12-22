#pragma once

// UnderMap — 钻地（Hook 版）：在高度更新函数里把视角高度常量改写为负值。
//
// 机制（CE 实测验证）：角色有一个「视角高度」组件，存两个常量字段：
//   +0x8C = 站立视角高度（原值 1.6f）
//   +0x90 = 蹲下视角高度（原值 1.2f）
// 游戏的高度更新函数每帧读取这两个常量做 lerp。钻地时把两个常量都改成负值，
// 无论站立/蹲下/奔跑插值结果都变负 → 视角沉到脚底以下（钻地），奔跑/起身
// 也不归位；恢复时写回 1.6 / 1.2。人物模型与碰撞不受影响。
//
//   Hook 点：mulss xmm1,[rax+90]（高度更新函数内，rax = 组件对象）。
//   在该处注入 shellcode：记录组件地址到 slot、把 [rax+8C]/[rax+90] 写成
//   由 DLL 控制的立即数、再执行原指令 mulss、最后跳回。shellcode 不破坏寄存器。
//
//   开关键：Ctrl（VK_CONTROL）上升沿切换。UWP 沙箱里 DLL 拿不到按键，故注入器
//   轮询 Ctrl 全局按键（GetAsyncKeyState）自增 MenuSharedState.underMapToggleKeySeq，
//   DLL 的 Run() 检测计数器变化翻转钻地状态，并刷新 shellcode 两个立即数。
namespace UnderMap
{
    extern bool isEnabled;

    void Install();

    void Uninstall();

    // 每帧调用：轮询 Ctrl 切换计数器翻转钻地状态并更新 shellcode 立即数；
    // 同时校验 hook 是否被游戏还原，若被还原则重新写入（防热更新/重载）。
    bool Run();
} // namespace UnderMap
