#pragma once

// NoClip — 无碰撞（飞天方案第二步，穿墙）。
//
// 逆向结论（2026-09-29，用 CE 硬件数据断点一步步实证定位，非静态猜测）：
//
//   角色移动的碰撞检测不是 Bullet 的 btCollisionObject/btRigidBody（那些是
//   子弹/场景用的），而是角色自己的「胶囊体 sweep 检测」：
//
//   移动组件 Update  sub_140392470
//     -> 移动+碰撞     sub_14064BC10
//     -> 胶囊体 sweep  sub_14064C5D0（构造 btCapsuleShapeZ）
//     -> convexSweep   sub_1404353B0
//     -> Bullet 引擎   sub_140AEE1E0（convexSweepTest）
//     -> 返回 hit fraction（碰撞比例，1.0 = 无碰撞，<1.0 = 撞墙缩短位移）
//
//   sweep 检测里对 hit fraction 的判断：
//     1404355B0: comiss xmm0, xmm7      ; 1.0 vs hit fraction
//     1404355B3: jbe  loc_140435768     ; fraction >= 1.0（无碰撞）才跳
//   碰撞后位置 = 起始 + hit_fraction * 位移。
//
//   patch 点：AOB 定位（comiss xmm0,xmm7 ; jbe +disp ; movss xmm10,[rbp-70]），
//     原字节：0F 86 AF 01 00 00   （jbe +0x1AF）
//     patch： E9 B0 01 00 00 90   （jmp +0x1B0，无条件走「无碰撞」路径）
//   效果：hit fraction < 1.0（撞墙）时也走无碰撞分支，角色直接穿墙。
namespace NoClip
{
    extern bool isEnabled;

    void Install();

    void Uninstall();

    // 每帧调用：检查 patch 是否被还原，若被还原则重新写入（防热更新/重载）。
    bool Run();
} // namespace NoClip
