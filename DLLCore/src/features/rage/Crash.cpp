#include "Crash.h"
#include "memory.h"
#include <Windows.h>
#include <stdint.h>

#include "features.h"

static bool g_Installed = false;
static Crash::Mode g_Mode = Crash::Mode::Off;
static uintptr_t g_HookAddr = 0;
static BYTE g_OrigBytes[6] = {0};
static LPVOID g_Shellcode = nullptr;

// AOB: 8B 91 9C 03 00 00 4C 8B F1
//      ^^^^^^^^^^^^^^^^^^^^  hook point (6 bytes)
//                            ^^^^^^^^^^^  for uniqueness only (3 bytes)
static const BYTE pattern[] = {
    0x8B, 0x91, 0x9C, 0x03, 0x00, 0x00, // mov edx, [rcx+0x39C]
    0x4C, 0x8B, 0xF1 // mov r14, rcx
};
static constexpr char mask[] = "****??***";

static void BuildShellcode(const DWORD writeValue)
{
    if (!g_Shellcode)
        return;

    const auto code = static_cast<BYTE *>(g_Shellcode);
    size_t i = 0;
    constexpr DWORD zero = 0;

    // mov dword ptr [rcx+0x39C], writeValue
    code[i++] = 0xC7;
    code[i++] = 0x81;
    constexpr DWORD dispatch39C = 0x39C;
    memcpy(&code[i], &dispatch39C, 4);
    i += 4;
    memcpy(&code[i], &writeValue, 4);
    i += 4;

    // mov edx, [rcx+0x39C]
    code[i++] = 0x8B;
    code[i++] = 0x91;
    memcpy(&code[i], &dispatch39C, 4);
    i += 4;

    // jmp [rip+0] → INJECT + 6
    code[i++] = 0xFF;
    code[i++] = 0x25;
    memcpy(&code[i], &zero, 4);
    i += 4;
    const uintptr_t retAddr = g_HookAddr + 6;
    memcpy(&code[i], &retAddr, 8);
    i += 8;
}

void Crash::Install()
{
    if (g_Installed)
        return;

    g_HookAddr = Memory::FindPattern(GAME_MODULE, pattern, mask);
    if (!g_HookAddr)
        return;

    // Allocate near the hook address
    if (!g_Shellcode)
    {
        g_Shellcode = Memory::AllocateNear(g_HookAddr);
        if (!g_Shellcode)
        {
            g_HookAddr = 0;
            return;
        }
    }

    // Write the correct value based on current mode
    const DWORD val =
            (g_Mode == Mode::GlobalDisconnect) ? 0x8BAD0000 : 0xAF500000;
    BuildShellcode(val);

    __try
    {
        DWORD oldProt;
        VirtualProtect(reinterpret_cast<LPVOID>(g_HookAddr), 6,
                       PAGE_EXECUTE_READWRITE, &oldProt);
        memcpy(g_OrigBytes, reinterpret_cast<LPVOID>(g_HookAddr), 6);

        // jmp rel32 + nop = 6 bytes
        BYTE jmp[6] = {0xE9, 0x00, 0x00, 0x00, 0x00, 0x90};
        const auto rel = static_cast<int32_t>(
            reinterpret_cast<uintptr_t>(g_Shellcode) - (g_HookAddr + 5));
        memcpy(&jmp[1], &rel, 4);
        memcpy(reinterpret_cast<LPVOID>(g_HookAddr), jmp, 6);

        VirtualProtect(reinterpret_cast<LPVOID>(g_HookAddr), 6, oldProt, &oldProt);

        g_Installed = true;
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
        g_Installed = false;
    }
}

void Crash::Uninstall()
{
    if (!g_Installed)
        return;

    __try
    {
        if (g_HookAddr)
        {
            DWORD oldProt;
            VirtualProtect(reinterpret_cast<LPVOID>(g_HookAddr), 6,
                           PAGE_EXECUTE_READWRITE, &oldProt);
            memcpy(reinterpret_cast<LPVOID>(g_HookAddr), g_OrigBytes, 6);
            VirtualProtect(reinterpret_cast<LPVOID>(g_HookAddr), 6, oldProt,
                           &oldProt);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }

    g_HookAddr = 0;
    g_Installed = false;
}

void Crash::SetMode(const Mode mode)
{
    if (mode == g_Mode)
        return;

    // If already installed, rebuild shellcode live
    if (g_Installed && g_Shellcode)
    {
        const DWORD val =
                (mode == Mode::GlobalDisconnect) ? 0x8BAD0000 : 0xAF500000;
        DWORD oldProt;
        VirtualProtect(g_Shellcode, 0x1000, PAGE_EXECUTE_READWRITE, &oldProt);
        BuildShellcode(val);
        VirtualProtect(g_Shellcode, 0x1000, oldProt, &oldProt);
    }

    g_Mode = mode;
}

Crash::Mode Crash::GetMode()
{
    return g_Mode;
}
