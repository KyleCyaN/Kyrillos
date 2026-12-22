#include "ChangeMatch.h"
#include "memory.h"
#include "features.h"

#include <Windows.h>
#include <stdint.h>

namespace ChangeMatch
{
    static constexpr BYTE kBroadcastPattern[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp-8+arg_8], rbx
        0x48, 0x89, 0x74, 0x24, 0x00, // mov [rsp-8+arg_10], rsi
        0x48, 0x89, 0x7C, 0x24, 0x00, // mov [rsp-8+arg_18], rdi
        0x55, // push rbp
        0x41, 0x54, // push r12
        0x41, 0x55, // push r13
        0x41, 0x56, // push r14
        0x41, 0x57, // push r15
        0x48, 0x8D, 0xAC, 0x24, 0x00, 0x00, 0x00, 0x00, // lea rbp, [rsp-540h]
        0x48, 0x81, 0xEC, 0x00, 0x00, 0x00, 0x00, // sub rsp, 640h
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:__security_cookie
        0x48, 0x33, 0xC4, // xor rax, rsp
        0x48, 0x89, 0x85, 0x00, 0x00, 0x00, 0x00, // mov [rbp+560h+var_30], rax
        0x0F, 0xB6, 0xFA, // movzx edi, dl
        0x4C, 0x8B, 0xF9, // mov r15, rcx
        0x45, 0x33, 0xED, // xor r13d, r13d
        0x41, 0x8B, 0xF5, // mov esi, r13d
        0x44, 0x89, 0x6C, 0x24, 0x00, // mov [rsp+660h+var_620], r13d
        0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, // mov rcx, cs:qword_7FF611C47FD0
        0x48, 0x85, 0xC9, // test rcx, rcx
    };
    static constexpr char kBroadcastMask[] =
            "****?" // mov [rsp-8+arg_8], rbx
            "****?" // mov [rsp-8+arg_10], rsi
            "****?" // mov [rsp-8+arg_18], rdi
            "*" // push rbp
            "**" // push r12
            "**" // push r13
            "**" // push r14
            "**" // push r15
            "****????" // lea rbp, [rsp-540h]
            "***????" // sub rsp, 640h
            "***????" // mov rax, cs:__security_cookie
            "***" // xor rax, rsp
            "***????" // mov [rbp+560h+var_30], rax
            "***" // movzx edi, dl
            "***" // mov r15, rcx
            "***" // xor r13d, r13d
            "***" // mov esi, r13d
            "****?" // mov [rsp+660h+var_620], r13d
            "***????" // mov rcx, cs:qword_7FF611C47FD0
            "***"; // test rcx, rcx
    static_assert(sizeof(kBroadcastPattern) == sizeof(kBroadcastMask) - 1, "AOB/mask length mismatch");

    static constexpr BYTE kMsgSingletonPattern[] = {
        0x48, 0x89, 0x05, 0x00, 0x00, 0x00, 0x00, // mov cs:qword_7FF611C47FD0, rax
        0xB9, 0x00, 0x00, 0x00, 0x00, // mov ecx, 150h; Size
        0xFF, 0x15, 0x00, 0x00, 0x00, 0x00, // call cs:__imp_malloc
        0x48, 0x8B, 0xD8, // mov rbx, rax
        0x4C, 0x8D, 0x35, 0x00, 0x00, 0x00, 0x00, // lea r14, ??_7TMpWeaponInfo@@6B@; const TMpWeaponInfo::`vftable'
        0x48, 0x85, 0xC0, // test rax, rax
        0x74, 0x00, // jz short loc_7FF610186312
        0x33, 0xD2, // xor edx, edx; Val
        0x41, 0xB8, 0x00, 0x00, 0x00, 0x00, // mov r8d, 150h; Size
        0x48, 0x8B, 0xC8, // mov rcx, rax; void *
    };
    static constexpr char kMsgSingletonMask[] =
            "***????" // mov cs:qword_7FF611C47FD0, rax
            "*????" // mov ecx, 150h; Size
            "**????" // call cs:__imp_malloc
            "***" // mov rbx, rax
            "***????" // lea r14, ??_7TMpWeaponInfo@@6B@; const TMpWeaponInfo::`vftable'
            "***" // test rax, rax
            "*?" // jz short loc_7FF610186312
            "**" // xor edx, edx; Val
            "**????" // mov r8d, 150h; Size
            "***"; // mov rcx, rax; void *
    static_assert(sizeof(kMsgSingletonPattern) == sizeof(kMsgSingletonMask) - 1, "AOB/mask length mismatch");

    static uintptr_t g_broadcastFn = 0;
    static uintptr_t g_msgSingletonAddr = 0;

    static uintptr_t ResolveBroadcastFn()
    {
        if (g_broadcastFn)
            return g_broadcastFn;
        g_broadcastFn = Memory::FindUniquePattern(GAME_MODULE, kBroadcastPattern, kBroadcastMask);
        return g_broadcastFn;
    }

    static uintptr_t ResolveMsgSingletonAddr()
    {
        if (g_msgSingletonAddr)
            return g_msgSingletonAddr;
        const uintptr_t insn =
                Memory::FindUniquePattern(GAME_MODULE, kMsgSingletonPattern, kMsgSingletonMask);
        if (!insn)
            return 0;
        const int32_t disp = *reinterpret_cast<const int32_t *>(insn + 3);
        g_msgSingletonAddr = insn + 7 + disp; // mov [rip+disp],rax
        return g_msgSingletonAddr;
    }

    static void Broadcast()
    {
        const uintptr_t broadcastFn = ResolveBroadcastFn();
        const uintptr_t msgSingletonAddr = ResolveMsgSingletonAddr();
        if (!broadcastFn || !msgSingletonAddr)
            return;

        uintptr_t msgSingleton = 0;
        if (!Memory::SafeReadPtr(msgSingletonAddr, msgSingleton) || !msgSingleton)
            return;

        const uintptr_t mgrAddr = Memory::ResolveAddress(SPECTATOR_BASE);
        uintptr_t mpManager = 0;
        if (!mgrAddr || !Memory::SafeReadPtr(mgrAddr, mpManager) || !mpManager)
            return;

        using BroadcastFn = void(__fastcall *)(uintptr_t, char);
        reinterpret_cast<BroadcastFn>(broadcastFn)(mpManager, 1);
    }

    void Trigger()
    {
        Broadcast();
    }
}
