#pragma once

// ============================================================================
// InstantReload（秒换弹 + 无拉栓）
//
// 当前实现逐帧访问动画记录并写入速度，不安装该函数的 detour。
// 以下汇编只说明字段来源（iOS 脚本 mc5_verrou2.js 的 PC 移植）：
//   游戏的「动画播放」函数 sub_1401EA260 在每次写「动画记录速度」时执行：
//
//      mov rax, [rdx+38h]           ; records = [anim 对象 + 0x38]
//      mulss xmm0, [rdi+1BCh]       ; 速度 = 基准速度 × 倍率
//      imul rcx, r8, 98h            ; rcx = index * 152
//      movss [rax+rcx+10h], xmm0    ; 宿主的原始写速度指令
//
//   此时 [rax+rcx+4] 是「动画标识 f4」：
//     67          = 空闲
//     333/1000    = 拉栓(Pump) / 换弹(Reload) 的装填段
//     3167/3168   = 换弹收尾段
//     8000        = 走路
//   且 index==0 正是「换弹/拉栓/走路」共用的主槽位（rec[0]/rec[00]）。
//
//   Hook 逻辑：当 index==0 且 100 < f4 < 5000（换弹/拉栓动画）时，把本次
//   写入的速度改成 100.0（瞬间播放），其余动画（走路/空闲/持枪）保持原速。
//
//   效果：换弹瞬间完成 + 弹药正常补满 + 收尾瞬间；拉栓也瞬间（= 无拉栓）。
//        因为 hook 在「写速度」指令处改值，游戏每次重置速度都会被盖回，
//        等价于持续写，但更隐蔽、无每帧扫链。
// ============================================================================

namespace InstantReload
{
    extern bool isEnabled;
    extern int g_reloadSpeedIndex; // 加速倍率档位索引（0..kReloadSpeedPresetCount-1）

    // 加速倍率档位（卡档位，1.0 ~ 10000.0）。只能从这些预设值里选，不能任意调。
    // 默认索引 4 = 20.0x（与旧版硬编码 kFastSpeed 一致）。
    inline extern const float kReloadSpeedPresets[] = {
        1.0f, 2.0f, 5.0f, 10.0f, 20.0f, 50.0f, 100.0f,
        200.0f, 500.0f, 1000.0f, 2000.0f, 5000.0f, 10000.0f,
    };
    inline extern constexpr int kReloadSpeedPresetCount =
            (int) (sizeof(kReloadSpeedPresets) / sizeof(kReloadSpeedPresets[0]));

    void Install();

    void Uninstall();

    bool Run();
} // namespace InstantReload
