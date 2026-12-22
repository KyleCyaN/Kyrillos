#pragma once
#include <stdint.h>

namespace SilentAimbot
{
    // 静默自瞄定位准星的样式枚举。
    enum CrosshairStyle : int
    {
        CrosshairModern = 0, // 现代科技（青/白发光环 + 旋转弧 + 刻度）
        CrosshairHolo, // 全息环形锁定（多层发光环 + 旋转扫描弧）
        CrosshairHex, // 六边形蜂窝（六边形框 + 内旋转六边形 + 顶点光点）
        CrosshairPulse, // 能量脉冲（呼吸扩散波 + 十字闪电 + 中心核）
        CrosshairScope, // 瞄准镜刻度（圆形瞄具 + 密位刻度 + 菱形中心）
        CrosshairLaserTri, // 三角镭射（三向镭射线 + 外三角框）
        CrosshairBoxTrack, // 追踪方框（动态方框 + 四角节点 + 中心十字）
        CrosshairStyleCount,
    };

    inline extern const char *CROSSHAIR_STYLE_KEYS[] = {
        "battle.aimbot.silent.crosshair.modern",
        "battle.aimbot.silent.crosshair.holo",
        "battle.aimbot.silent.crosshair.hex",
        "battle.aimbot.silent.crosshair.pulse",
        "battle.aimbot.silent.crosshair.scope",
        "battle.aimbot.silent.crosshair.lasertri",
        "battle.aimbot.silent.crosshair.boxtrack",
    };

    inline extern constexpr int CROSSHAIR_STYLE_COUNT =
            (int) (sizeof(CROSSHAIR_STYLE_KEYS) / sizeof(CROSSHAIR_STYLE_KEYS[0]));

    void Install();

    void Uninstall();

    void Run();

    void RenderCrosshair();

    void DrawAimLine();

    void SetTargetPos(const float targetPos[3]);

    void ClearTarget();

    void SetLocalPos(const float localPos[3]);

    // Coherent render-to-game-thread snapshot. Independent of the real crosshair.
    // Only selection paths that passed SilentAimbot's LOS/FOV checks publish it.
    struct AutoFireTarget
    {
        uintptr_t actor;
        uintptr_t owner;
        float position[3];
        uint64_t sampledAtMs;
    };

    bool GetAutoFireTarget(AutoFireTarget &target);

    extern bool isEnabled;
    extern float g_targetHeadPos[3];
    extern float g_localPos[3];
    extern float g_undergroundOrigin[3];
    extern bool g_hasTarget;
    extern float g_silentFov;
    extern int g_silentBoneIndex;
    extern bool g_silentAutoSelectBone;
    extern int g_silentCrosshairStyle;
    extern volatile int64_t g_frameTick;
    extern volatile int64_t g_targetSetTick;
    extern bool g_targetIsAlive; // true = target is alive (HP > 34)

    extern float g_bestHeadScreen[2];
    extern bool g_hasBestForRender;
} // namespace SilentAimbot
