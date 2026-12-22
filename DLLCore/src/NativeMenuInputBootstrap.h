#pragma once
#include <Windows.h>

// Native UI bootstrap only; no fixed RVA or previous-build fallback.
namespace NativeMenuInput::Bootstrap
{
    struct Signature
    {
        const BYTE *bytes;
        const char *mask;
        SIZE_T span;
    };

    inline constexpr BYTE kPointerMovedBytes[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov     [rsp-8+arg_8], rbx
        0x55, // push    rbp
        0x56, // push    rsi
        0x57, // push    rdi
        0x41, 0x54, // push    r12
        0x41, 0x55, // push    r13
        0x41, 0x56, // push    r14
        0x41, 0x57, // push    r15
        0x48, 0x8D, 0x6C, 0x24, 0x00, // lea     rbp, [rsp-27h]
        0x48, 0x81, 0xEC, 0x00, 0x00, 0x00, 0x00, // sub     rsp, 0F0h
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov     rax, cs:__security_cookie
        0x48, 0x33, 0xC4, // xor     rax, rsp
        0x48, 0x89, 0x45, 0x00, // mov     [rbp+57h+var_40], rax
        0x49, 0x8B, 0xF8, // mov     rdi, r8
        0x48, 0x89, 0x4D, 0x00, // mov     [rbp+57h+var_C0], rcx
        0x33, 0xF6, // xor     esi, esi
        0x89, 0x75, 0x00, // mov     [rbp+57h+var_54], esi
        0xE8, 0x00, 0x00, 0x00, 0x00, // call    native_target
        0x84, 0xC0, // test    al, al
        0x0F, 0x85, 0x00, 0x00, 0x00, 0x00, // jnz     native_target
        0xE8, 0x00, 0x00, 0x00, 0x00, // call    native_target
        0x40, 0x38, 0x70, 0x01, // cmp     [rax+1], sil
        0x0F, 0x85, 0x00, 0x00, 0x00, 0x00, // jnz     native_target
    };
    inline constexpr char kPointerMovedMask[] =
            "****?" // mov     [rsp-8+arg_8], rbx
            "*" // push    rbp
            "*" // push    rsi
            "*" // push    rdi
            "**" // push    r12
            "**" // push    r13
            "**" // push    r14
            "**" // push    r15
            "****?" // lea     rbp, [rsp-27h]
            "***????" // sub     rsp, 0F0h
            "***????" // mov     rax, cs:__security_cookie
            "***" // xor     rax, rsp
            "***?" // mov     [rbp+57h+var_40], rax
            "***" // mov     rdi, r8
            "***?" // mov     [rbp+57h+var_C0], rcx
            "**" // xor     esi, esi
            "**?" // mov     [rbp+57h+var_54], esi
            "*????" // call    native_target
            "**" // test    al, al
            "**????" // jnz     native_target
            "*????" // call    native_target
            "****" // cmp     [rax+1], sil
            "**????"; // jnz     native_target
    static_assert(sizeof(kPointerMovedBytes) == sizeof(kPointerMovedMask) - 1, "PointerMoved pattern length");
    inline constexpr Signature kPointerMoved{kPointerMovedBytes, kPointerMovedMask, 5};
    inline constexpr BYTE kRelativeMouseMovedBytes[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov     [rsp+arg_8], rbx
        0x57, // push    rdi
        0x48, 0x83, 0xEC, 0x00, // sub     rsp, 60h
        0x49, 0x8B, 0x00, // mov     rax, [r8]
        0x48, 0x8D, 0x54, 0x24, 0x00, // lea     rdx, [rsp+68h+var_18]
        0x48, 0x8B, 0xF9, // mov     rdi, rcx
        0x48, 0xC7, 0x44, 0x24, 0x00, 0x00, 0x00, 0x00, 0x00, // mov     [rsp+68h+var_18], 0
        0x49, 0x8B, 0xC8, // mov     rcx, r8
        0x49, 0x8B, 0xD8, // mov     rbx, r8
        0xFF, 0x50, 0x30, // call    qword ptr [rax+30h]
        0x85, 0xC0, // test    eax, eax
        0x78, 0x00, // js      short native_target
        0x48, 0x8B, 0x03, // mov     rax, [rbx]
        0x48, 0x8D, 0x54, 0x24, 0x00, // lea     rdx, [rsp+68h+var_10]
        0x48, 0x8B, 0xCB, // mov     rcx, rbx
        0x48, 0xC7, 0x44, 0x24, 0x00, 0x00, 0x00, 0x00, 0x00, // mov     [rsp+68h+var_10], 0
        0xFF, 0x50, 0x30, // call    qword ptr [rax+30h]
        0x85, 0xC0, // test    eax, eax
        0x78, 0x00, // js      short native_target
        0x44, 0x8B, 0x4C, 0x24, 0x00, // mov     r9d, dword ptr [rsp+68h+var_18+4]
        0x44, 0x8B, 0x44, 0x24, 0x00, // mov     r8d, dword ptr [rsp+68h+var_10]
    };
    inline constexpr char kRelativeMouseMovedMask[] =
            "****?" // mov     [rsp+arg_8], rbx
            "*" // push    rdi
            "***?" // sub     rsp, 60h
            "***" // mov     rax, [r8]
            "****?" // lea     rdx, [rsp+68h+var_18]
            "***" // mov     rdi, rcx
            "****?****" // mov     [rsp+68h+var_18], 0
            "***" // mov     rcx, r8
            "***" // mov     rbx, r8
            "***" // call    qword ptr [rax+30h]
            "**" // test    eax, eax
            "*?" // js      short native_target
            "***" // mov     rax, [rbx]
            "****?" // lea     rdx, [rsp+68h+var_10]
            "***" // mov     rcx, rbx
            "****?****" // mov     [rsp+68h+var_10], 0
            "***" // call    qword ptr [rax+30h]
            "**" // test    eax, eax
            "*?" // js      short native_target
            "****?" // mov     r9d, dword ptr [rsp+68h+var_18+4]
            "****?"; // mov     r8d, dword ptr [rsp+68h+var_10]
    static_assert(sizeof(kRelativeMouseMovedBytes) == sizeof(kRelativeMouseMovedMask) - 1,
                  "RelativeMouseMoved pattern length");
    inline constexpr Signature kRelativeMouseMoved{kRelativeMouseMovedBytes, kRelativeMouseMovedMask, 5};
}
