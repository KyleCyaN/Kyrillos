#include "UnderMap.h"
#include "memory.h"
#include "menu.h"
#include "shared.h"
#include <Windows.h>
#include <string.h>

#include "features.h"

bool UnderMap::isEnabled = false;

// ── 视角高度常量 ──
static constexpr float kUndergroundDepth = -10.0f; // 钻地深度（脚底以下，米）
static constexpr float kStandingHeight = 1.6f; // 站立视角高度（恢复用）
static constexpr float kCrouchHeight = 1.2f; // 蹲下视角高度（恢复用）

// ── Hook 点 ──
// mulss xmm1,[rax+90]：高度更新函数内读取蹲下高度的指令，此处 rax = 组件对象。
static constexpr BYTE g_pattern[] = {
    0xF3, 0x0F, 0x59, 0x88, 0x00, 0x00, 0x00, 0x00, // mulss xmm1, dword ptr [rax+90h]
    0xF3, 0x0F, 0x59, 0x80, 0x00, 0x00, 0x00, 0x00, // mulss xmm0, dword ptr [rax+8Ch]
    0xF3, 0x0F, 0x58, 0xC1, // addss xmm0, xmm1
    0xF3, 0x0F, 0x11, 0x83, 0x00, 0x00, 0x00, 0x00, // movss dword ptr [rbx+4C0h], xmm0
    0xF3, 0x0F, 0x11, 0x44, 0x24, 0x00, // movss [rsp+48h+var_20], xmm0
    0x48, 0x8B, 0x01, // mov rax, [rcx]
    0xFF, 0x90, 0x00, 0x00, 0x00, 0x00, // call qword ptr [rax+170h]
    0x48, 0x8B, 0x83, 0x00, 0x00, 0x00, 0x00, // mov rax, [rbx+190h]
    0xC7, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, // mov dword ptr [rax+70h], 0
    0x0F, 0x28, 0x74, 0x24, 0x00, // movaps xmm6, [rsp+48h+var_18]
    0x48, 0x83, 0xC4, 0x00, // add rsp, 40h
    0x5B, // pop rbx
};
static constexpr char g_mask[] =
        "****????" // mulss xmm1, dword ptr [rax+90h]
        "****????" // mulss xmm0, dword ptr [rax+8Ch]
        "****" // addss xmm0, xmm1
        "****????" // movss dword ptr [rbx+4C0h], xmm0
        "*****?" // movss [rsp+48h+var_20], xmm0
        "***" // mov rax, [rcx]
        "**????" // call qword ptr [rax+170h]
        "***????" // mov rax, [rbx+190h]
        "**?????" // mov dword ptr [rax+70h], 0
        "****?" // movaps xmm6, [rsp+48h+var_18]
        "***?" // add rsp, 40h
        "*"; // pop rbx
static_assert(sizeof(g_pattern) == sizeof(g_mask) - 1, "AOB/mask length mismatch");
static constexpr size_t kOrigLen = 8; // mulss xmm1,[rax+90] 指令长度

// ── shellcode 布局（48 字节）──────────────────────────────────────────────
//   [0 ] 48 89 05 ?? ?? ?? ??           mov [rip+disp32], rax   （记录组件地址到 slot）
//   [7 ] C7 80 8C 00 00 00 ?? ?? ?? ??  mov dword ptr [rax+8C], imm_stand
//   [17] C7 80 90 00 00 00 ?? ?? ?? ??  mov dword ptr [rax+90], imm_crouch
//   [27] F3 0F 59 88 90 00 00 00        mulss xmm1,[rax+90]   （原指令）
//   [35] E9 ?? ?? ?? ??                 jmp back
//   [40] slot（8 字节，存最近一次执行时的组件地址，Uninstall 恢复用）
// ───────────────────────────────────────────────────────────────────────────
static constexpr size_t kShellcodeSize = 48;
static constexpr size_t kImmStandOffset = 13; // mov [rax+8C],imm32 的立即数偏移
static constexpr size_t kImmCrouchOffset = 23; // mov [rax+90],imm32 的立即数偏移
static constexpr size_t kJmpBackOffset = 35; // jmp back 偏移
static constexpr size_t kSlotOffset = 40; // 记录组件地址的 slot 偏移

// ── 运行态 ──
static uintptr_t g_hookAddr = 0; // hook 点（游戏模块内）
static uintptr_t g_shell = 0; // shellcode 起始地址（RWX 页）
static uintptr_t g_immStand = 0; // shellcode 里站立立即数的绝对地址
static uintptr_t g_immCrouch = 0; // shellcode 里蹲下立即数的绝对地址
static uintptr_t g_slot = 0; // shellcode 里记录组件地址的 slot 绝对地址
static BYTE g_origBytes[kOrigLen] = {}; // hook 点原始字节（Uninstall 恢复用）
static bool g_installed = false;

static bool g_underground = false; // 当前是否钻地（Ctrl 切换）
static LONG g_lastToggleSeq = 0; // 上一次看到的 Ctrl 切换计数器

// 把 shellcode 里两个立即数刷新为当前钻地状态对应的值：
// 钻地时站立/蹲下都写 -10（奔跑/起身也不归位），正常时写 1.6 / 1.2。
static void ApplyHeightValues()
{
    const float stand = g_underground ? kUndergroundDepth : kStandingHeight;
    const float crouch = g_underground ? kUndergroundDepth : kCrouchHeight;
    if (g_immStand)
        Memory::WriteFloat(g_immStand, stand);
    if (g_immCrouch)
        Memory::WriteFloat(g_immCrouch, crouch);
    // 立即数属于代码流，flush 一下避免 CPU 取指到旧的立即数。
    FlushInstructionCache(GetCurrentProcess(),
                          reinterpret_cast<LPCVOID>(g_shell), kShellcodeSize);
}

// 把 E9 rel32 + 3×NOP 写到 hook 点（覆盖 8 字节 mulss）。
static void PatchHook()
{
    BYTE patch[kOrigLen];
    patch[0] = 0xE9;
    const int32_t rel = static_cast<int32_t>(g_shell - (g_hookAddr + 5));
    memcpy(patch + 1, &rel, sizeof(rel));
    for (size_t i = 5; i < kOrigLen; ++i)
        patch[i] = 0x90; // NOP 补齐到 8 字节

    DWORD oldProt = 0;
    VirtualProtect(reinterpret_cast<LPVOID>(g_hookAddr), kOrigLen,
                   PAGE_EXECUTE_READWRITE, &oldProt);
    memcpy(reinterpret_cast<LPVOID>(g_hookAddr), patch, kOrigLen);
    VirtualProtect(reinterpret_cast<LPVOID>(g_hookAddr), kOrigLen, oldProt,
                   &oldProt);
    FlushInstructionCache(GetCurrentProcess(),
                          reinterpret_cast<LPCVOID>(g_hookAddr), kOrigLen);
}

void UnderMap::Install()
{
    if (g_installed)
        return;

    g_hookAddr = Memory::FindUniquePattern(GAME_MODULE, g_pattern, g_mask);
    if (!g_hookAddr)
        return;

    g_shell = reinterpret_cast<uintptr_t>(Memory::AllocateNear(g_hookAddr));
    if (!g_shell)
    {
        g_hookAddr = 0;
        return;
    }

    // 保存原始字节（Uninstall 恢复用）。
    memcpy(g_origBytes, reinterpret_cast<LPCVOID>(g_hookAddr), kOrigLen);

    // 组装 shellcode（立即数先写 0，随后 ApplyHeightValues 填真实值）。
    BYTE code[kShellcodeSize];
    memset(code, 0, sizeof(code));
    // mov [rip+disp32], rax — 把组件地址记录到末尾 slot（Uninstall 恢复用）。
    code[0] = 0x48;
    code[1] = 0x89;
    code[2] = 0x05;
    const int32_t slotDisp = static_cast<int32_t>(kSlotOffset - 7);
    memcpy(code + 3, &slotDisp, sizeof(slotDisp));
    // mov dword ptr [rax+8C], imm32（站立高度）。
    code[7] = 0xC7;
    code[8] = 0x80;
    code[9] = 0x8C;
    code[10] = 0x00;
    code[11] = 0x00;
    code[12] = 0x00;
    // mov dword ptr [rax+90], imm32（蹲下高度）。
    code[17] = 0xC7;
    code[18] = 0x80;
    code[19] = 0x90;
    code[20] = 0x00;
    code[21] = 0x00;
    code[22] = 0x00;
    // mulss xmm1,[rax+90]（原指令）。
    code[27] = 0xF3;
    code[28] = 0x0F;
    code[29] = 0x59;
    code[30] = 0x88;
    code[31] = 0x90;
    code[32] = 0x00;
    code[33] = 0x00;
    code[34] = 0x00;
    // jmp back。
    code[35] = 0xE9;
    const int32_t backRel = static_cast<int32_t>(
        (g_hookAddr + kOrigLen) - (g_shell + kJmpBackOffset + 5));
    memcpy(code + 36, &backRel, sizeof(backRel));
    // slot 保持 0（memset 已清零）。

    // 写入 shellcode（RWX 页，可直接写）。
    memcpy(reinterpret_cast<LPVOID>(g_shell), code, kShellcodeSize);

    g_immStand = g_shell + kImmStandOffset;
    g_immCrouch = g_shell + kImmCrouchOffset;
    g_slot = g_shell + kSlotOffset;

    // 复位钻地状态，记录当前 Ctrl 计数器基线（避免安装前注入器已自增的 seq
    // 导致首次误翻转），写入正常高度（1.6 / 1.2）。
    g_underground = false;
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
        g_lastToggleSeq = static_cast<LONG>(ms->underMapToggleKeySeq);
    ApplyHeightValues();

    // 挂上 hook。
    PatchHook();

    g_installed = true;
}

void UnderMap::Uninstall()
{
    if (!g_installed)
        return;

    // 先恢复 hook 点原始字节，停止 shellcode 继续把高度常量写成 -10。
    if (g_hookAddr)
    {
        DWORD oldProt = 0;
        VirtualProtect(reinterpret_cast<LPVOID>(g_hookAddr), kOrigLen,
                       PAGE_EXECUTE_READWRITE, &oldProt);
        memcpy(reinterpret_cast<LPVOID>(g_hookAddr), g_origBytes, kOrigLen);
        VirtualProtect(reinterpret_cast<LPVOID>(g_hookAddr), kOrigLen, oldProt,
                       &oldProt);
        FlushInstructionCache(GetCurrentProcess(),
                              reinterpret_cast<LPCVOID>(g_hookAddr), kOrigLen);
    }

    // 再恢复游戏内存里的高度常量原值（1.6 / 1.2）。shellcode 钻地时每帧把
    // [组件+8C]/[组件+90] 都写成 -10，单纯恢复 hook 点不会还原这两个字段
    // （游戏不再重写常量），导致关闭后仍钻地。用 shellcode 记录的组件地址
    // 写回。必须在恢复 hook 点之后、释放 shellcode 之前执行（slot 仍在 shellcode 内）。
    if (g_slot)
    {
        uintptr_t comp = 0;
        if (Memory::SafeReadPtr(g_slot, comp) && comp)
        {
            Memory::WriteFloat(comp + 0x8C, kStandingHeight); // 1.6
            Memory::WriteFloat(comp + 0x90, kCrouchHeight); // 1.2
        }
    }

    if (g_shell)
    {
        Memory::FreeNear(reinterpret_cast<void *>(g_shell));
        g_shell = 0;
    }

    g_hookAddr = 0;
    g_immStand = 0;
    g_immCrouch = 0;
    g_slot = 0;
    g_installed = false;
    g_underground = false;
}

bool UnderMap::Run()
{
    // 轮询 Ctrl 切换计数器（注入器在 Ctrl 上升沿自增）。每次变化翻转钻地状态。
    // Install 已记录基线，所以第一次按 Ctrl 就会翻转，无「首键被吞」问题。
    if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
    {
        const LONG seq = static_cast<LONG>(ms->underMapToggleKeySeq);
        if (seq != g_lastToggleSeq)
        {
            g_lastToggleSeq = seq;
            g_underground = !g_underground;
            ApplyHeightValues();
        }
    }

    // 防热更新/重载：校验 hook 点第一字节是否仍为 jmp，被还原则重写。
    if (g_installed && g_hookAddr && g_shell)
    {
        uint8_t cur = 0;
        if (!Memory::SafeReadByte(g_hookAddr, cur) || cur != 0xE9)
            PatchHook();
    }

    return g_installed;
}
