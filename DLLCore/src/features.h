#pragma once
#include <stdio.h>
#include <stdint.h>
#include <windows.h>

#define GAME_MODULE "WindowsEntryPoint.Windows_W10.exe"

// =============================================================================
// AOB Patterns & Masks (from Cheat Engine "find what accesses this address")
// Typed byte arrays have no implicit terminator; mask strings have one.
// Keep one complete instruction per row in both the AOB and its mask.
// Existing bytes and masks are preserved except corrected mask row lengths.
// =============================================================================

// --- MOUSE_EVENT (+1CF5D08) ---
// mov rbx, [rip+disp32]  ; 7 bytes, disp at +3
inline constexpr BYTE GAME_MOUSE_EVENT_PATTERN[] = {
    0x48, 0x8B, 0x1D, 0x00, 0x00, 0x00, 0x00, // mov rbx, cs:qword_7FF611C4CD08
    0x48, 0x85, 0xDB, // test rbx, rbx
    0x75, 0x05, // jnz short loc_7FF60FFAE490
    0x49, 0x8B, 0xDC, // mov rbx, r12
    0xEB, 0x12, // jmp short loc_7FF60FFAE4A2
    0x48, 0x8B, 0x5B, 0x50, // mov rbx, [rbx+50h]
    0x48, 0x85, 0xDB, // test rbx, rbx
    0x74, 0x09, // jz short loc_7FF60FFAE4A2
    0x48, 0x8B, 0x03, // mov rax, [rbx]
    0x48, 0x8B, 0xCB, // mov rcx, rbx
    0xFF, 0x50, 0x08, // call qword ptr [rax+8]
};
inline constexpr char GAME_MOUSE_EVENT_MASK[] =
        "***????" // mov rbx, cs:qword_7FF611C4CD08
        "***" // test rbx, rbx
        "**" // jnz short loc_7FF60FFAE490
        "***" // mov rbx, r12
        "**" // jmp short loc_7FF60FFAE4A2
        "****" // mov rbx, [rbx+50h]
        "***" // test rbx, rbx
        "**" // jz short loc_7FF60FFAE4A2
        "***" // mov rax, [rbx]
        "***" // mov rcx, rbx
        "***"; // call qword ptr [rax+8]
static_assert(sizeof(GAME_MOUSE_EVENT_PATTERN) == sizeof(GAME_MOUSE_EVENT_MASK) - 1,
              "GAME_MOUSE_EVENT AOB/mask length mismatch");

// --- KEY_INSERT (+1CF0D53) ---
// cmp byte [rip+disp32], imm  ; 7 bytes, disp at +2, imm at +6
// Four complete instructions occupy 26 bytes; the mask covers all 26.
inline constexpr BYTE KEY_INSERT_PATTERN[] = {
    0x80, 0x3D, 0x00, 0x00, 0x00, 0x00, 0x00, // cmp cs:byte_7FF611C47D53, 0
    0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz loc_7FF60FFEF907
    0x89, 0xB5, 0xF0, 0x10, 0x00, 0x00, // mov [rbp+1330h+var_240], esi
    0x4C, 0x89, 0xB5, 0xE8, 0x10, 0x00, 0x00, // mov [rbp+1330h+var_248], r14
};

inline constexpr char KEY_INSERT_MASK[] =
        "**?????" // cmp cs:byte_7FF611C47D53, 0
        "**????" // jz loc_7FF60FFEF907
        "******" // mov [rbp+1330h+var_240], esi
        "*******"; // mov [rbp+1330h+var_248], r14
static_assert(sizeof(KEY_INSERT_PATTERN) == sizeof(KEY_INSERT_MASK) - 1,
              "KEY_INSERT AOB/mask length mismatch");

// --- KEY_SPACE (+1CF0D04) ---
// cmp byte [rip+disp32], imm  ; 7 bytes, disp at +2, imm at +6
// First 16 bytes (4 instructions) are sufficient for a unique match,
// and the "je short" (74 7E) distinguishes it from KEY_INSERT's "jz near"
inline constexpr BYTE KEY_SPACE_PATTERN[] = {
    0x80, 0x3D, 0x00, 0x00, 0x00, 0x00, 0x00, // cmp cs:byte_7FF611C47D04, 0
    0x74, 0x7E, // jz short loc_7FF60FFE9C1D
    0x89, 0x75, 0x30, // mov [rbp+1330h+var_1300], esi
    0x4C, 0x89, 0x75, 0x28, // mov [rbp+1330h+var_1308], r14
};

inline constexpr char KEY_SPACE_MASK[] =
        "**?????" // cmp cs:byte_7FF611C47D04, 0
        "**" // jz short loc_7FF60FFE9C1D
        "***" // mov [rbp+1330h+var_1300], esi
        "****"; // mov [rbp+1330h+var_1308], r14
static_assert(sizeof(KEY_SPACE_PATTERN) == sizeof(KEY_SPACE_MASK) - 1,
              "KEY_SPACE AOB/mask length mismatch");

// --- LOCAL_PLAYER_BASE (+1CF36B8) ---
// mov rax, [rip+disp32]  ; 7 bytes, disp at +3
inline constexpr BYTE LOCAL_PLAYER_BASE_PATTERN[] = {
    0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:qword_7FF611C4A6B8
    0x48, 0x85, 0xC0, // test rax, rax
    0x74, 0x0D, // jz short loc_7FF6100B216F
    0x83, 0xB8, 0x80, 0x00, 0x00, 0x00, 0x01, // cmp dword ptr [rax+80h], 1
    0x74, 0x04, // jz short loc_7FF6100B216F
    0x8B, 0x16, // mov edx, [rsi]
    0xEB, 0x09, // jmp short loc_7FF6100B2178
    0x8B, 0xCF, // mov ecx, edi
    0xE8, 0x00, 0x00, 0x00, 0x00, // call sub_7FF610726D20
    0x8B, 0xD0, // mov edx, eax
    0x44, 0x8B, 0xC7, // mov r8d, edi
    0xE8, 0x00, 0x00, 0x00, 0x00, // call sub_7FF6100B1170
    0xFF, 0xC7, // inc edi
};

inline constexpr char LOCAL_PLAYER_BASE_MASK[] =
        "***????" // mov rax, cs:qword_7FF611C4A6B8
        "***" // test rax, rax
        "**" // jz short loc_7FF6100B216F
        "*******" // cmp dword ptr [rax+80h], 1
        "**" // jz short loc_7FF6100B216F
        "**" // mov edx, [rsi]
        "**" // jmp short loc_7FF6100B2178
        "**" // mov ecx, edi
        "*????" // call sub_7FF610726D20
        "**" // mov edx, eax
        "***" // mov r8d, edi
        "*????" // call sub_7FF6100B1170
        "**"; // inc edi
static_assert(sizeof(LOCAL_PLAYER_BASE_PATTERN) == sizeof(LOCAL_PLAYER_BASE_MASK) - 1,
              "LOCAL_PLAYER_BASE AOB/mask length mismatch");

// --- SPECTATOR_BASE (+1CFBC48) ---
// 观战 spectator base 全局指针。引用代码以 `mov rax, [rip+disp]` 开头，disp
// 解析到 +0x1CFBC48。AOB 起始即 mov rax 指令（7 字节），disp 位于 +3。
// 后续的 [reg+disp8/disp32] 偏移量、两条 je 的条件跳转 disp、以及所有 0x00
// 字节全部模糊匹配（'?'），只保留 opcode/modrm/REX 前缀等稳定结构字节，保证
// 游戏小版本更新（结构偏移微调）后仍能唯一命中。
inline constexpr BYTE SPECTATOR_BASE_PATTERN[] = {
    0x48, 0x8B, 0x05, 0xAB, 0xCA, 0xC1, 0x01, // mov rax, cs:manager
    0x49, 0x89, 0x5B, 0x00, // mov [r11+18h], rbx
    0x4D, 0x89, 0x7B, 0x00, // mov [r11-38h], r15
    0x41, 0x0F, 0x29, 0x73, 0x00, // movaps xmmword ptr [r11-48h], xmm6
    0x80, 0xB8, 0x00, 0x00, 0x00, 0x00, 0x00, // cmp byte ptr [rax+0BCh], 0
    0x41, 0x0F, 0x29, 0x7B, 0x00, // movaps xmmword ptr [r11-58h], xmm7
    0x45, 0x0F, 0x29, 0x43, 0x00, // movaps xmmword ptr [r11-68h], xmm8
    0x45, 0x0F, 0x29, 0x4B, 0x00, // movaps xmmword ptr [r11-78h], xmm9
    0x45, 0x0F, 0x29, 0xA3, 0x00, 0x00, 0x00, 0x00, // movaps xmmword ptr [r11-0A8h], xmm12
    0xF3, 0x44, 0x0F, 0x10, 0x25, 0x00, 0x00, 0x00, 0x00, // movss xmm12, cs:dword_7FF6118D2ED0
    0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz loc_7FF61002F524
    0x83, 0xB9, 0x00, 0x00, 0x00, 0x00, 0x00, // cmp dword ptr [rcx+0D0h], 1
    0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz loc_7FF61002F524
    0x48, 0x8B, 0x99, 0x00, 0x00, 0x00, 0x00, // mov rbx, [rcx+0B8h]
    0x48, 0x85, 0xDB, // test rbx, rbx
};

inline constexpr char SPECTATOR_BASE_MASK[] =
        "*******" // mov rax, cs:manager
        "***?" // mov [r11+18h], rbx
        "***?" // mov [r11-38h], r15
        "****?" // movaps xmmword ptr [r11-48h], xmm6
        "**?????" // cmp byte ptr [rax+0BCh], 0
        "****?" // movaps xmmword ptr [r11-58h], xmm7
        "****?" // movaps xmmword ptr [r11-68h], xmm8
        "****?" // movaps xmmword ptr [r11-78h], xmm9
        "****????" // movaps xmmword ptr [r11-0A8h], xmm12
        "*****????" // movss xmm12, cs:dword_7FF6118D2ED0
        "**????" // jz loc_7FF61002F524
        "**?????" // cmp dword ptr [rcx+0D0h], 1
        "**????" // jz loc_7FF61002F524
        "***????" // mov rbx, [rcx+0B8h]
        "***"; // test rbx, rbx
static_assert(sizeof(SPECTATOR_BASE_PATTERN) == sizeof(SPECTATOR_BASE_MASK) - 1,
              "SPECTATOR_BASE AOB/mask length mismatch");

// --- MOVER_BASE (+1CFA740) ---
// 移动组件管理器全局指针。引用代码 sub_1404691E0（尾部）：
//   mov rcx,[rip+disp] ; addss xmm1,xmm2 ; 栈上构造结构体后 call。
// disp 解析到 +0x1CFA740，mov rcx 指令 7 字节，disp 位于 +3。
// 后续 [rsp+disp8]/[rsp+disp32] 的偏移量、各 imm32 立即数、call rel32 跳转
// 地址、以及所有 0x00 字节全部模糊（'?'），只保留 opcode/modrm/REX 前缀等
// 稳定结构字节，保证结构偏移微调后仍唯一命中。
inline constexpr BYTE MOVER_BASE_PATTERN[] = {
    0x48, 0x8B, 0x0D, 0xDC, 0x14, 0x89, 0x01, // mov rcx, cs:qword_7FF611C4A740
    0xF3, 0x0F, 0x58, 0xCA, // addss xmm1, xmm2
    0xC7, 0x44, 0x24, 0x00, 0x00, 0x00, 0x00, 0x00, // mov [rsp+98h+var_60], 2
    0x4C, 0x8D, 0x4C, 0x24, 0x00, // lea r9, [rsp+98h+var_38]
    0xC7, 0x44, 0x24, 0x00, 0x00, 0x00, 0x00, 0x00, // mov [rsp+98h+var_68], 1
    0x4C, 0x8D, 0x44, 0x24, 0x00, // lea r8, [rsp+98h+var_28]
    0x48, 0xC7, 0x44, 0x24, 0x00, 0x00, 0x00, 0x00, 0x00, // mov [rsp+98h+var_70], 0
    0x48, 0x8D, 0x94, 0x24, 0x00, 0x00, 0x00, 0x00, // lea rdx, [rsp+98h+var_18]
    0xF3, 0x0F, 0x11, 0x44, 0x24, 0x00, // movss [rsp+98h+var_28], xmm0
    0xF3, 0x0F, 0x11, 0x4C, 0x24, 0x00, // movss [rsp+98h+var_24], xmm1
    0xF3, 0x0F, 0x11, 0x5C, 0x24, 0x00, // movss [rsp+98h+var_20], xmm3
    0x48, 0xC7, 0x44, 0x24, 0x00, 0x00, 0x00, 0x00, 0x00, // mov [rsp+98h+var_48], 0
    0xC7, 0x44, 0x24, 0x00, 0x00, 0x00, 0x00, 0x00, // mov [rsp+98h+var_40], 0
    0x48, 0xC7, 0x44, 0x24, 0x00, 0x00, 0x00, 0x00, 0x00, // mov [rsp+98h+var_38], 0
    0xC7, 0x44, 0x24, 0x00, 0x00, 0x00, 0x00, 0x00, // mov [rsp+98h+var_30], 0
    0x48, 0x89, 0x44, 0x24, 0x00, // mov [rsp+98h+var_78], rax
    0xE8, 0x00, 0x00, 0x00, 0x00, // call PhysicsWorld_RaycastClosestActor
    0x48, 0x81, 0xC4, 0x00, 0x00, 0x00, 0x00, // add rsp, 98h
    0xC3, // retn
};

inline constexpr char MOVER_BASE_MASK[] =
        "*******" // mov rcx, cs:qword_7FF611C4A740
        "****" // addss xmm1, xmm2
        "***?????" // mov [rsp+98h+var_60], 2
        "****?" // lea r9, [rsp+98h+var_38]
        "***?????" // mov [rsp+98h+var_68], 1
        "****?" // lea r8, [rsp+98h+var_28]
        "****?????" // mov [rsp+98h+var_70], 0
        "****????" // lea rdx, [rsp+98h+var_18]
        "*****?" // movss [rsp+98h+var_28], xmm0
        "*****?" // movss [rsp+98h+var_24], xmm1
        "*****?" // movss [rsp+98h+var_20], xmm3
        "****?????" // mov [rsp+98h+var_48], 0
        "***?????" // mov [rsp+98h+var_40], 0
        "****?????" // mov [rsp+98h+var_38], 0
        "***?????" // mov [rsp+98h+var_30], 0
        "****?" // mov [rsp+98h+var_78], rax
        "*????" // call PhysicsWorld_RaycastClosestActor
        "***????" // add rsp, 98h
        "*"; // retn
static_assert(sizeof(MOVER_BASE_PATTERN) == sizeof(MOVER_BASE_MASK) - 1,
              "MOVER_BASE AOB/mask length mismatch");

// --- MULTI_PLAYER_BASE (+1CF37E0) ---
// mov rax, [rip+disp32]  ; 7 bytes, disp at +3
inline constexpr BYTE MULTI_PLAYER_BASE_PATTERN[] = {
    0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:g_ZoneManager
    0x83, 0x78, 0x28, 0x00, // cmp dword ptr [rax+28h], 0
    0x0F, 0x8F, 0x00, 0x00, 0x00, 0x00, // jg def_7FF6102E367C
    0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:qword_7FF611C4A920
    0x80, 0xB8, 0x45, 0x01, 0x00, 0x00, 0x00, // cmp byte ptr [rax+145h], 0
    0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz loc_7FF6102E3351
    0x48, 0x8D, 0x4F, 0x20, // lea rcx, [rdi+20h]
    0x48, 0x8B, 0x01, // mov rax, [rcx]
    0x8B, 0xD6, // mov edx, esi
    0xFF, 0x50, 0x10, // call qword ptr [rax+10h]
    0x8B, 0xD6, // mov edx, esi
    0x48, 0x8B, 0xCF, // mov rcx, rdi
    0xE8, 0x00, 0x00, 0x00, 0x00, // call sub_7FF6102E8550
};

inline constexpr char MULTI_PLAYER_BASE_MASK[] =
        "***????" // mov rax, cs:g_ZoneManager
        "****" // cmp dword ptr [rax+28h], 0
        "**????" // jg def_7FF6102E367C
        "***????" // mov rax, cs:qword_7FF611C4A920
        "*******" // cmp byte ptr [rax+145h], 0
        "**????" // jz loc_7FF6102E3351
        "****" // lea rcx, [rdi+20h]
        "***" // mov rax, [rcx]
        "**" // mov edx, esi
        "***" // call qword ptr [rax+10h]
        "**" // mov edx, esi
        "***" // mov rcx, rdi
        "*????"; // call sub_7FF6102E8550
static_assert(sizeof(MULTI_PLAYER_BASE_PATTERN) == sizeof(MULTI_PLAYER_BASE_MASK) - 1,
              "MULTI_PLAYER_BASE AOB/mask length mismatch");

inline constexpr BYTE GAME_SESSION_PATTERN[] = {
    0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:manager
    0x49, 0x89, 0x5B, 0x18, // mov [r11+18h], rbx
    0x4D, 0x89, 0x7B, 0xC8, // mov [r11-38h], r15
    0x41, 0x0F, 0x29, 0x73, 0xB8, // movaps xmmword ptr [r11-48h], xmm6
    0x80, 0xB8, 0xBC, 0x00, 0x00, 0x00, 0x00, // cmp byte ptr [rax+0BCh], 0
    0x41, 0x0F, 0x29, 0x7B, 0xA8, // movaps xmmword ptr [r11-58h], xmm7
    0x45, 0x0F, 0x29, 0x43, 0x98, // movaps xmmword ptr [r11-68h], xmm8
    0x45, 0x0F, 0x29, 0x4B, 0x88, // movaps xmmword ptr [r11-78h], xmm9
    0x45, 0x0F, 0x29, 0xA3, 0x58, 0xFF, 0xFF, 0xFF, // movaps xmmword ptr [r11-0A8h], xmm12
    0xF3, 0x44, 0x0F, 0x10, 0x25, 0x00, 0x00, 0x00, 0x00, // movss xmm12, cs:dword_7FF6118D2ED0
    0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz loc_7FF61002F524
    0x83, 0xB9, 0xD0, 0x00, 0x00, 0x00, 0x01, // cmp dword ptr [rcx+0D0h], 1
    0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz loc_7FF61002F524
    0x48, 0x8B, 0x99, 0xB8, 0x00, 0x00, 0x00, // mov rbx, [rcx+0B8h]
    0x48, 0x85, 0xDB, // test rbx, rbx
};

inline constexpr char GAME_SESSION_MASK[] =
        "***????" // mov rax, cs:manager
        "****" // mov [r11+18h], rbx
        "****" // mov [r11-38h], r15
        "*****" // movaps xmmword ptr [r11-48h], xmm6
        "***????" // cmp byte ptr [rax+0BCh], 0
        "*****" // movaps xmmword ptr [r11-58h], xmm7
        "*****" // movaps xmmword ptr [r11-68h], xmm8
        "*****" // movaps xmmword ptr [r11-78h], xmm9
        "********" // movaps xmmword ptr [r11-0A8h], xmm12
        "*****????" // movss xmm12, cs:dword_7FF6118D2ED0
        "**????" // jz loc_7FF61002F524
        "***???*" // cmp dword ptr [rcx+0D0h], 1
        "**????" // jz loc_7FF61002F524
        "****???" // mov rbx, [rcx+0B8h]
        "***"; // test rbx, rbx
static_assert(sizeof(GAME_SESSION_PATTERN) == sizeof(GAME_SESSION_MASK) - 1,
              "GAME_SESSION AOB/mask length mismatch");

// --- CORE_BASE (+1CFABB8) ---
// mov rcx, [rip+disp32]  ; 7 bytes, disp at +3
// （核心数据管理器 qword_141CFABB8。注意：不是 1CF3BB8，1CF3BB8 处是空指针。）
inline constexpr BYTE CORE_BASE_PATTERN[] = {
    0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, // mov rcx, cs:g_ArmoryDatabase
    0x4C, 0x8D, 0x4C, 0x24, 0x24, // lea r9, [rsp+48h+var_24]
    0x44, 0x8B, 0xC6, // mov r8d, esi
    0xE8, 0x00, 0x00, 0x00, 0x00, // call ArmoryDatabase_TryGetModifierFloat
    0x84, 0xC0, // test al, al
    0x74, 0x19, // jz short loc_7FF61016795F
    0x40, 0x84, 0xED, // test bpl, bpl
    0x74, 0x08, // jz short loc_7FF610167953
    0xF3, 0x0F, 0x58, 0x5C, 0x24, 0x24, // addss xmm3, [rsp+48h+var_24]
    0xEB, 0x06, // jmp short loc_7FF610167959
    0xF3, 0x0F, 0x59, 0x5C, 0x24, 0x24, // mulss xmm3, [rsp+48h+var_24]
    0xF3, 0x0F, 0x11, 0x5C, 0x24, 0x20, // movss [rsp+48h+var_28], xmm3
    0x48, 0xFF, 0xC3, // inc rbx
    0x48, 0x3B, 0xDF, // cmp rbx, rdi
};

inline constexpr char CORE_BASE_MASK[] =
        "***????" // mov rcx, cs:g_ArmoryDatabase
        "*****" // lea r9, [rsp+48h+var_24]
        "***" // mov r8d, esi
        "*????" // call ArmoryDatabase_TryGetModifierFloat
        "**" // test al, al
        "**" // jz short loc_7FF61016795F
        "***" // test bpl, bpl
        "**" // jz short loc_7FF610167953
        "******" // addss xmm3, [rsp+48h+var_24]
        "**" // jmp short loc_7FF610167959
        "******" // mulss xmm3, [rsp+48h+var_24]
        "******" // movss [rsp+48h+var_28], xmm3
        "***" // inc rbx
        "***"; // cmp rbx, rdi
static_assert(sizeof(CORE_BASE_PATTERN) == sizeof(CORE_BASE_MASK) - 1,
              "CORE_BASE AOB/mask length mismatch");

inline constexpr BYTE BULLET_TRACE_MANAGER_PATTERN[] = {
    0x48, 0x8B, 0x1D, 0x00, 0x00, 0x00, 0x00, // mov rbx, cs:qword_7FF611C4A740
    0x80, 0xBB, 0xC8, 0x01, 0x00, 0x00, 0x00, // cmp byte ptr [rbx+1C8h], 0
    0x74, 0x1C, // jz short loc_7FF60FFE8A9F
    0x48, 0x8B, 0x8B, 0xC0, 0x01, 0x00, 0x00, // mov rcx, [rbx+1C0h]
    0x48, 0x85, 0xC9, // test rcx, rcx
    0x74, 0x10, // jz short loc_7FF60FFE8A9F
    0x48, 0x83, 0xC1, 0x18, // add rcx, 18h
    0xE8, 0x00, 0x00, 0x00, 0x00, // call sub_7FF611341FB0
    0xC6, 0x83, 0xC8, 0x01, 0x00, 0x00, 0x00, // mov byte ptr [rbx+1C8h], 0
    0xE8, 0x00, 0x00, 0x00, 0x00, // call sub_7FF60FFE0950
    0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, // mov rcx, cs:manager
    0x48, 0x8B, 0x41, 0x10, // mov rax, [rcx+10h]
    0x48, 0x85, 0xC0, // test rax, rax
};

inline constexpr char BULLET_TRACE_MANAGER_MASK[] =
        "***????" // mov rbx, cs:qword_7FF611C4A740
        "*******" // cmp byte ptr [rbx+1C8h], 0
        "**" // jz short loc_7FF60FFE8A9F
        "*******" // mov rcx, [rbx+1C0h]
        "***" // test rcx, rcx
        "**" // jz short loc_7FF60FFE8A9F
        "****" // add rcx, 18h
        "*????" // call sub_7FF611341FB0
        "*******" // mov byte ptr [rbx+1C8h], 0
        "*????" // call sub_7FF60FFE0950
        "***????" // mov rcx, cs:manager
        "****" // mov rax, [rcx+10h]
        "***"; // test rax, rax
static_assert(sizeof(BULLET_TRACE_MANAGER_PATTERN) == sizeof(BULLET_TRACE_MANAGER_MASK) - 1,
              "BULLET_TRACE_MANAGER AOB/mask length mismatch");

inline constexpr BYTE GAME_OBJ_PATTERN[] = {
    0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, // mov rcx, cs:qword_7FF611C4A938
    0xE8, 0x00, 0x00, 0x00, 0x00, // call sub_7FF61052A0A0
    0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, // mov rcx, cs:qword_7FF611C4A6D8
    0xE8, 0x00, 0x00, 0x00, 0x00, // call sub_7FF610EA51D0
    0x48, 0x8B, 0x5C, 0x24, 0x60, // mov rbx, [rsp+58h+arg_0]
    0x0F, 0x28, 0x74, 0x24, 0x30, // movaps xmm6, [rsp+58h+var_28]
    0x0F, 0x28, 0x7C, 0x24, 0x20, // movaps xmm7, [rsp+58h+var_38]
    0x48, 0x83, 0xC4, 0x40, // add rsp, 40h
    0x5F, // pop rdi
    0x5E, // pop rsi
    0x5D, // pop rbp
    0xC3, // retn
};

inline constexpr char GAME_OBJ_MASK[] =
        "***????" // mov rcx, cs:qword_7FF611C4A938
        "*????" // call sub_7FF61052A0A0
        "***????" // mov rcx, cs:qword_7FF611C4A6D8
        "*????" // call sub_7FF610EA51D0
        "*****" // mov rbx, [rsp+58h+arg_0]
        "*****" // movaps xmm6, [rsp+58h+var_28]
        "*****" // movaps xmm7, [rsp+58h+var_38]
        "****" // add rsp, 40h
        "*" // pop rdi
        "*" // pop rsi
        "*" // pop rbp
        "*"; // retn
static_assert(sizeof(GAME_OBJ_PATTERN) == sizeof(GAME_OBJ_MASK) - 1,
              "GAME_OBJ AOB/mask length mismatch");

// --- CAMPAIGN_BASE: CAIController global pointer word (current RVA0x1CFA6E0) ---
// User-supplied AOB. First mov rcx,[rip+disp32]: len7, disp at+3.
inline constexpr BYTE CAMPAIGN_BASE_PATTERN[] = {
    0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, // mov rcx, cs:g_AIController
    0x8B, 0xD6, // mov edx, esi
    0xE8, 0x00, 0x00, 0x00, 0x00, // call sub_7FF610201D50
    0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, // mov rcx, cs:g_ZoneManager
    0xE8, 0x00, 0x00, 0x00, 0x00, // call sub_7FF610403B60
    0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, // mov rcx, cs:qword_7FF611C4A800
    0x48, 0x8D, 0x05, 0x00, 0x00, 0x00, 0x00, // lea rax, sub_7FF610034DF0
    0x8B, 0xD6, // mov edx, esi
    0x48, 0x89, 0x01, // mov [rcx], rax
    0xE8, 0x00, 0x00, 0x00, 0x00, // call sub_7FF610402F90
    0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, // mov rcx, cs:g_ZoneManager
    0xE8, 0x00, 0x00, 0x00, 0x00, // call sub_7FF610403BF0
    0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, // mov rcx, cs:qword_7FF611C4A800
    0x48, 0x8D, 0x05, 0x00, 0x00, 0x00, 0x00, // lea rax, sub_7FF610034DE0
    0x8B, 0xD6, // mov edx, esi
    0x48, 0x89, 0x01, // mov [rcx], rax
};
inline constexpr char CAMPAIGN_BASE_MASK[] =
        "***????" // mov rcx, cs:g_AIController
        "**" // mov edx, esi
        "*????" // call sub_7FF610201D50
        "***????" // mov rcx, cs:g_ZoneManager
        "*????" // call sub_7FF610403B60
        "***????" // mov rcx, cs:qword_7FF611C4A800
        "***????" // lea rax, sub_7FF610034DF0
        "**" // mov edx, esi
        "***" // mov [rcx], rax
        "*????" // call sub_7FF610402F90
        "***????" // mov rcx, cs:g_ZoneManager
        "*????" // call sub_7FF610403BF0
        "***????" // mov rcx, cs:qword_7FF611C4A800
        "***????" // lea rax, sub_7FF610034DE0
        "**" // mov edx, esi
        "***"; // mov [rcx], rax
static_assert(sizeof(CAMPAIGN_BASE_PATTERN) == sizeof(CAMPAIGN_BASE_MASK) - 1,
              "CAMPAIGN_BASE AOB/mask length mismatch");

extern uintptr_t g_MouseEventOffset;
extern uintptr_t g_KeyInsertOffset;
extern uintptr_t g_KeySpaceOffset;
extern uintptr_t g_LocalPlayerBaseOffset;
extern uintptr_t g_CampaignBaseOffset;
extern uintptr_t g_SpectatorBaseOffset;
extern uintptr_t g_MoverBaseOffset;
extern uintptr_t g_MultiPlayerBaseOffset;
extern uintptr_t g_CoreBaseOffset;
extern uintptr_t g_BulletTraceManagerOffset;

// Called once during DLL initialization.
// Scans GAME_MODULE memory for each AOB pattern, extracts offsets,
// and builds all expression strings into the global buffers below.
void InitFeatureOffsets();

// =============================================================================
// Global expression buffers — declared here, defined in features.cpp.
// Using extern char[] (instead of inline functions) so their addresses are
// compile-time constants, satisfying the constexpr requirements in
// memory.cpp's InitAddressCache.
// =============================================================================

// --- 6 base-address expression buffers ---
extern char g_MouseEventExpr[128];
extern char g_KeyInsertExpr[128];
extern char g_KeySpaceExpr[128];
extern char g_LocalPlayerBaseExpr[128];
extern char g_CampaignBaseExpr[128];
extern char g_SpectatorBaseExpr[128];
extern char g_MoverBaseExpr[128];
extern char g_MultiPlayerBaseExpr[128];
extern char g_CoreBaseExpr[128];
extern char g_BulletTraceManagerExpr[128];
extern char g_GameObjExpr[128];
extern char g_GameSessionExpr[128];

#define GAME_MOUSE_EVENT g_MouseEventExpr
#define KEY_INSERT g_KeyInsertExpr
#define KEY_SPACE g_KeySpaceExpr
#define LOCAL_PLAYER_BASE g_LocalPlayerBaseExpr
#define CAMPAIGN_BASE g_CampaignBaseExpr
#define SPECTATOR_BASE g_SpectatorBaseExpr
#define MOVER_BASE g_MoverBaseExpr
#define MULTI_PLAYER_BASE g_MultiPlayerBaseExpr
#define CORE_BASE g_CoreBaseExpr
#define BULLET_TRACE_MANAGER g_BulletTraceManagerExpr
#define GAME_OBJ g_GameObjExpr
#define GAME_SESSION g_GameSessionExpr

// --- Composite expression buffers ---
extern char g_HealthExpr[256];
extern char g_MouseLeftButtonStatusExpr[256];
extern char g_MouseRightButtonStatusExpr[256];
extern char g_PrimaryCurrentAmmo1Expr[256];
extern char g_PrimaryCurrentAmmo2Expr[256];
extern char g_PrimaryTotalAmmo1Expr[256];
extern char g_PrimaryTotalAmmo2Expr[256];
extern char g_SecondaryCurrentAmmo1Expr[256];
extern char g_SecondaryCurrentAmmo2Expr[256];
extern char g_SecondaryTotalAmmo1Expr[256];
extern char g_SecondaryTotalAmmo2Expr[256];
extern char g_FlashBang1Expr[256];
extern char g_FlashBang2Expr[256];
extern char g_ConcussionGrenade1Expr[256];
extern char g_ConcussionGrenade2Expr[256];
extern char g_ImpactGrenade1Expr[256];
extern char g_ImpactGrenade2Expr[256];
extern char g_StickyMine1Expr[256];
extern char g_StickyMine2Expr[256];
extern char g_CoreHighPowerExpr[256];
extern char g_CoreHairTriggerExpr[256];
extern char g_CoreApExpr[256];
extern char g_CoreScorcherDamageExpr[256];
extern char g_CoreScorcherKeepTimeExpr[256];
extern char g_CoreSixthSenseRangeExpr[256];
extern char g_CoreSeerKeepTimeExpr[256];
extern char g_CoreSeerColdTimeExpr[256];
extern char g_EnemyListExpr[256];
extern char g_ViewMatrixExpr[256];
extern char g_LocalPlayerPositionExpr[256];
extern char g_FpsYawExpr[256];
extern char g_FpsPitchExpr[256];
extern char g_TeamFriendExpr[256];
extern char g_CrosshairStateExpr[256];
extern char g_FireStateExpr[256];
extern char g_FOVExpr[256];

#define HEALTH_EXPR g_HealthExpr
#define MOUSE_LEFT_BUTTON_STATUS_EXPR g_MouseLeftButtonStatusExpr
#define MOUSE_RIGHT_BUTTON_STATUS_EXPR g_MouseRightButtonStatusExpr
#define PRIMARY_CURRENT_AMMO_1_EXPR g_PrimaryCurrentAmmo1Expr
#define PRIMARY_CURRENT_AMMO_2_EXPR g_PrimaryCurrentAmmo2Expr
#define PRIMARY_TOTAL_AMMO_1_EXPR g_PrimaryTotalAmmo1Expr
#define PRIMARY_TOTAL_AMMO_2_EXPR g_PrimaryTotalAmmo2Expr
#define SECONDARY_CURRENT_AMMO_1_EXPR g_SecondaryCurrentAmmo1Expr
#define SECONDARY_CURRENT_AMMO_2_EXPR g_SecondaryCurrentAmmo2Expr
#define SECONDARY_TOTAL_AMMO_1_EXPR g_SecondaryTotalAmmo1Expr
#define SECONDARY_TOTAL_AMMO_2_EXPR g_SecondaryTotalAmmo2Expr
#define FLASH_BANG_1_EXPR g_FlashBang1Expr
#define FLASH_BANG_2_EXPR g_FlashBang2Expr
#define CONCUSSION_GRENADE_1_EXPR g_ConcussionGrenade1Expr
#define CONCUSSION_GRENADE_2_EXPR g_ConcussionGrenade2Expr
#define IMPACT_GRENADE_1_EXPR g_ImpactGrenade1Expr
#define IMPACT_GRENADE_2_EXPR g_ImpactGrenade2Expr
#define STICKY_MINE_1_EXPR g_StickyMine1Expr
#define STICKY_MINE_2_EXPR g_StickyMine2Expr
#define CORE_HIGH_POWER_EXPR g_CoreHighPowerExpr
#define CORE_HAIR_TRIGGER_EXPR g_CoreHairTriggerExpr
#define CORE_AP_EXPR g_CoreApExpr
#define CORE_SCORCHER_DAGAME_EXPR g_CoreScorcherDamageExpr
#define CORE_SCORCHER_KEEP_TIME_EXPR g_CoreScorcherKeepTimeExpr
#define CORE_SIXTH_SENSE_RANGE_EXPR g_CoreSixthSenseRangeExpr
#define CORE_SEER_KEEP_TIME_EXPR g_CoreSeerKeepTimeExpr
#define CORE_SEER_COLD_TIME_EXPR g_CoreSeerColdTimeExpr
#define ENEMY_LIST_EXPR g_EnemyListExpr
#define VIEW_MATRIX_EXPR g_ViewMatrixExpr
#define LOCAL_PLAYER_POSITION_EXPR g_LocalPlayerPositionExpr
#define FPS_YAW_EXPR g_FpsYawExpr
#define FPS_PITCH_EXPR g_FpsPitchExpr
#define TEAM_FRIEND_EXPR g_TeamFriendExpr
#define CROSSHAIR_STATE_EXPR g_CrosshairStateExpr
#define FIRE_STATE_EXPR g_FireStateExpr
#define FOV g_FOVExpr

// MOUSE_EVENT macro already popped — define our own for internal use if needed.
// But we don't need it as a macro anymore; g_MouseEventExpr is used directly.

// KEY_NUMPAD — these use a different hardcoded offset, kept as-is for now
#define KEY_NUMPAD_2 GAME_MODULE "+01CF5C98->0x1EC" // 65536=true
#define KEY_NUMPAD_4 GAME_MODULE "+01CF5C98->0x1F0" // 1=true
#define KEY_NUMPAD_6 GAME_MODULE "+01CF5C98->0x1F0" // 65536=true
#define KEY_NUMPAD_8 GAME_MODULE "+01CF5C98->0x1F4" // 1=true

extern uint32_t currentAmmo;

extern bool isInfiniteHealth;
extern bool isInfiniteAmmo;
extern bool isChangeBullet;
extern bool isRapidFire;
extern bool isCustomFireRate;
extern bool isAimbot;
extern bool isSilentAimbot;
extern bool isAutoTrigger;
extern bool isDoubleTap;
extern bool isESP;
extern bool isBotRoom;
extern bool isUnlockCoreSlot;
extern bool isUnlimitedArmor;
extern bool isGhost;
extern bool isTeleportToHead;
extern bool isShowEnemy;
extern bool isShowFriend;
extern bool isShowArrow;
extern bool isShowDistance;
extern bool isShowPlayerNickname;
extern bool isShowPlayerDogTag;
extern bool isShowPlayerPosition;
extern bool isShowPlayerHealth;
extern bool isArrowOnFriend;
extern bool isDirectionIndicator;
extern bool isCornerBox;
extern bool isBox3D;
extern bool isBattlePass;
extern bool isEndEvents;
extern bool isUnlockItems;
extern bool isVIP;
extern bool isAssassination;
extern bool isRadar;
extern bool isAccuracy;
extern bool isFastMovement;
extern bool isRecoilless;
extern bool isFastRespawn;
extern bool isRespawn;
extern bool isRevive;
extern int crashMode;
extern bool isAntiCrash;
extern bool isAntiFreeze;
extern bool isSpeedHack;
extern float speedHackMultiplier;
extern bool isThermalVision;
extern bool isThirdPerson;
extern bool isWallhack;
extern bool isChams;
extern bool isFlyHack;
extern bool isNoClip;
extern bool isUnderMap;
extern bool isNoPump;
extern bool isInstantReload;
extern bool isSpinbot;

extern uintptr_t g_ModuleBase;
extern DWORD g_GlobalPointerOffset;

enum AmmoSlot { SLOT1 = 0, SLOT2 = 1 };

enum AmmoOp { ENC = 0, DEC = 1 };

uint32_t CryptAmmo(uint32_t value, AmmoSlot slot, AmmoOp op);

namespace Features
{
    void FeaturesByMemory();

    void FeaturesByAssembly();

    bool TryFeaturesShutdown(); // Checked restore results; no success on a failed restoration.
    void FeaturesShutdown();
} // namespace Features
