#pragma once
#include <windows.h>
#include <stddef.h>
// 每条汇编指令一行；BYTE 与 mask 的每一行严格对应。
// 0x00 对应 mask 中的 ? 才是通配；真实的常量 0 仍使用 * 精确匹配。
// 全局/虚表通过匹配点的有符号 RIP disp32 解码；不含模块 RVA 常量或旧版本后备地址。
namespace MenuInputGate::Verified
{
    struct Signature
    {
        const BYTE *bytes;
        const char *mask;
        SIZE_T span;
    };

    struct Anchor
    {
        Signature signature;
        unsigned instructionOffset, displacementOffset, instructionLength;
        ptrdiff_t adjustment;
    };

    inline constexpr unsigned kHookCount = 8;

    // 事件字节队列追加入口
    inline constexpr BYTE kQueueBytes[] = {
        0x48, 0x85, 0xD2, // test rdx, rdx
        0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz native_target ; 相对分支/调用位移通配
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp+arg_0], rbx
        0x48, 0x89, 0x6C, 0x24, 0x00, // mov [rsp+arg_8], rbp
        0x48, 0x89, 0x74, 0x24, 0x00, // mov [rsp+arg_10], rsi
        0x57, // push rdi
        0x41, 0x54, // push r12
        0x41, 0x55, // push r13
        0x41, 0x56, // push r14
        0x41, 0x57, // push r15
        0x48, 0x83, 0xEC, 0x00, // sub rsp, 20h
        0x45, 0x8B, 0xE8, // mov r13d, r8d
        0x4C, 0x8B, 0xE2, // mov r12, rdx
        0x48, 0x8B, 0xD9, // mov rbx, rcx
        0x41, 0x8D, 0x75, 0x03, // lea esi, [r13+3]
        0x83, 0xE6, 0xFC, // and esi, 0FFFFFFFCh
        0x8B, 0x49, 0x0C, // mov ecx, [rcx+0Ch]
        0x44, 0x8B, 0x43, 0x08, // mov r8d, [rbx+8]
        0x44, 0x03, 0xC6, // add r8d, esi
        0x49, 0x83, 0xC0, 0x04, // add r8, 4
        0x4C, 0x3B, 0xC1, // cmp r8, rcx
        0x0F, 0x86, 0x00, 0x00, 0x00, 0x00, // jbe native_target ; 相对分支/调用位移通配
    };
    inline constexpr char kQueueMask[] =
            "***" // test rdx, rdx
            "**????" // jz native_target ; 相对分支/调用位移通配
            "****?" // mov [rsp+arg_0], rbx
            "****?" // mov [rsp+arg_8], rbp
            "****?" // mov [rsp+arg_10], rsi
            "*" // push rdi
            "**" // push r12
            "**" // push r13
            "**" // push r14
            "**" // push r15
            "***?" // sub rsp, 20h
            "***" // mov r13d, r8d
            "***" // mov r12, rdx
            "***" // mov rbx, rcx
            "****" // lea esi, [r13+3]
            "***" // and esi, 0FFFFFFFCh
            "***" // mov ecx, [rcx+0Ch]
            "****" // mov r8d, [rbx+8]
            "***" // add r8d, esi
            "****" // add r8, 4
            "***" // cmp r8, rcx
            "**????"; // jbe native_target ; 相对分支/调用位移通配
    static_assert(sizeof(kQueueBytes) == sizeof(kQueueMask) - 1, "Queue AOB length");
    inline constexpr Signature kQueue{kQueueBytes, kQueueMask, 9};

    // 事件订阅者分发入口
    inline constexpr BYTE kDispatchBytes[] = {
        0x40, 0x53, // push rbx
        0x55, // push rbp
        0x56, // push rsi
        0x48, 0x83, 0xEC, 0x00, // sub rsp, 50h
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:__security_cookie ; RIP disp32 通配
        0x48, 0x33, 0xC4, // xor rax, rsp
        0x48, 0x89, 0x44, 0x24, 0x00, // mov [rsp+68h+var_28], rax
        0x48, 0x8B, 0xF2, // mov rsi, rdx
        0x48, 0x8B, 0xE9, // mov rbp, rcx
        0xE8, 0x00, 0x00, 0x00, 0x00, // call native_target ; 相对分支/调用位移通配
        0x48, 0x85, 0xC0, // test rax, rax
        0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz native_target ; 相对分支/调用位移通配
        0x8B, 0x46, 0x08, // mov eax, [rsi+8]
        0x83, 0xF8, 0x01, // cmp eax, 1
        0x76, 0x00, // jbe short native_target ; 相对分支/调用位移通配
        0x83, 0xF8, 0x69, // cmp eax, 69h ; 'i'
        0x0F, 0x85, 0x00, 0x00, 0x00, 0x00, // jnz native_target ; 相对分支/调用位移通配
        0xE8, 0x00, 0x00, 0x00, 0x00, // call native_target ; 相对分支/调用位移通配
        0x48, 0x8B, 0xC8, // mov rcx, rax
        0x48, 0x8B, 0xD6, // mov rdx, rsi
        0xE8, 0x00, 0x00, 0x00, 0x00, // call native_target ; 相对分支/调用位移通配
    };
    inline constexpr char kDispatchMask[] =
            "**" // push rbx
            "*" // push rbp
            "*" // push rsi
            "***?" // sub rsp, 50h
            "***????" // mov rax, cs:__security_cookie ; RIP disp32 通配
            "***" // xor rax, rsp
            "****?" // mov [rsp+68h+var_28], rax
            "***" // mov rsi, rdx
            "***" // mov rbp, rcx
            "*????" // call native_target ; 相对分支/调用位移通配
            "***" // test rax, rax
            "**????" // jz native_target ; 相对分支/调用位移通配
            "***" // mov eax, [rsi+8]
            "***" // cmp eax, 1
            "*?" // jbe short native_target ; 相对分支/调用位移通配
            "***" // cmp eax, 69h ; 'i'
            "**????" // jnz native_target ; 相对分支/调用位移通配
            "*????" // call native_target ; 相对分支/调用位移通配
            "***" // mov rcx, rax
            "***" // mov rdx, rsi
            "*????"; // call native_target ; 相对分支/调用位移通配
    static_assert(sizeof(kDispatchBytes) == sizeof(kDispatchMask) - 1, "Dispatch AOB length");
    inline constexpr Signature kDispatch{kDispatchBytes, kDispatchMask, 8};

    // 订阅与排队事件处理入口
    inline constexpr BYTE kPumpBytes[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp+arg_8], rbx
        0x48, 0x89, 0x6C, 0x24, 0x00, // mov [rsp+arg_10], rbp
        0x56, // push rsi
        0x57, // push rdi
        0x41, 0x56, // push r14
        0x48, 0x83, 0xEC, 0x00, // sub rsp, 40h
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:__security_cookie ; RIP disp32 通配
        0x48, 0x33, 0xC4, // xor rax, rsp
        0x48, 0x89, 0x44, 0x24, 0x00, // mov [rsp+58h+var_28], rax
        0x48, 0x8B, 0xF9, // mov rdi, rcx
        0x4C, 0x8D, 0x35, 0x00, 0x00, 0x00, 0x00, // lea r14, native_target ; RIP disp32 通配
        0x4C, 0x89, 0x74, 0x24, 0x00, // mov [rsp+58h+var_38], r14
        0x49, 0x8B, 0xCE, // mov rcx, r14; _Mtx_t
        0xFF, 0x15, 0x00, 0x00, 0x00, 0x00, // call cs:__imp__Mtx_lock ; RIP disp32 通配
        0x85, 0xC0, // test eax, eax
        0x74, 0x00, // jz short native_target ; 相对分支/调用位移通配
        0x8B, 0xC8, // mov ecx, eax
        0xFF, 0x15, 0x00, 0x00, 0x00, 0x00,
        // call cs:__imp_?_Throw_C_error@std@@YAXH@Z; std::_Throw_C_error(int) ; RIP disp32 通配
        0x90, // nop
        0x48, 0x8B, 0x77, 0x30, // mov rsi, [rdi+30h]
    };
    inline constexpr char kPumpMask[] =
            "****?" // mov [rsp+arg_8], rbx
            "****?" // mov [rsp+arg_10], rbp
            "*" // push rsi
            "*" // push rdi
            "**" // push r14
            "***?" // sub rsp, 40h
            "***????" // mov rax, cs:__security_cookie ; RIP disp32 通配
            "***" // xor rax, rsp
            "****?" // mov [rsp+58h+var_28], rax
            "***" // mov rdi, rcx
            "***????" // lea r14, native_target ; RIP disp32 通配
            "****?" // mov [rsp+58h+var_38], r14
            "***" // mov rcx, r14; _Mtx_t
            "**????" // call cs:__imp__Mtx_lock ; RIP disp32 通配
            "**" // test eax, eax
            "*?" // jz short native_target ; 相对分支/调用位移通配
            "**" // mov ecx, eax
            "**????" // call cs:__imp_?_Throw_C_error@std@@YAXH@Z; std::_Throw_C_error(int) ; RIP disp32 通配
            "*" // nop
            "****"; // mov rsi, [rdi+30h]
    static_assert(sizeof(kPumpBytes) == sizeof(kPumpMask) - 1, "Pump AOB length");
    inline constexpr Signature kPump{kPumpBytes, kPumpMask, 5};

    // 键盘状态更新入口
    inline constexpr BYTE kKeyboardBytes[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp-8+arg_0], rbx
        0x55, // push rbp
        0x56, // push rsi
        0x57, // push rdi
        0x41, 0x56, // push r14
        0x41, 0x57, // push r15
        0x48, 0x8D, 0x6C, 0x24, 0x00, // lea rbp, [rsp-37h]
        0x48, 0x81, 0xEC, 0x00, 0x00, 0x00, 0x00, // sub rsp, 0F0h
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:__security_cookie ; RIP disp32 通配
        0x48, 0x33, 0xC4, // xor rax, rsp
        0x48, 0x89, 0x45, 0x00, // mov [rbp+57h+var_30], rax
        0x49, 0x63, 0xD8, // movsxd rbx, r8d
        0x48, 0x63, 0xF2, // movsxd rsi, edx
        0xE8, 0x00, 0x00, 0x00, 0x00, // call native_target ; 相对分支/调用位移通配
        0x48, 0x8B, 0xC8, // mov rcx, rax; this
        0xE8, 0x00, 0x00, 0x00, 0x00,
        // call ?precision@ios_base@std@@QEBA_JXZ; std::ios_base::precision(void) ; 相对分支/调用位移通配
        0x48, 0x8B, 0xC8, // mov rcx, rax
        0x33, 0xD2, // xor edx, edx
        0xE8, 0x00, 0x00, 0x00, 0x00, // call native_target ; 相对分支/调用位移通配
        0x48, 0x8B, 0xD0, // mov rdx, rax
        0x83, 0xFB, 0xFF, // cmp ebx, 0FFFFFFFFh
    };
    inline constexpr char kKeyboardMask[] =
            "****?" // mov [rsp-8+arg_0], rbx
            "*" // push rbp
            "*" // push rsi
            "*" // push rdi
            "**" // push r14
            "**" // push r15
            "****?" // lea rbp, [rsp-37h]
            "***????" // sub rsp, 0F0h
            "***????" // mov rax, cs:__security_cookie ; RIP disp32 通配
            "***" // xor rax, rsp
            "***?" // mov [rbp+57h+var_30], rax
            "***" // movsxd rbx, r8d
            "***" // movsxd rsi, edx
            "*????" // call native_target ; 相对分支/调用位移通配
            "***" // mov rcx, rax; this
            "*????" // call ?precision@ios_base@std@@QEBA_JXZ; std::ios_base::precision(void) ; 相对分支/调用位移通配
            "***" // mov rcx, rax
            "**" // xor edx, edx
            "*????" // call native_target ; 相对分支/调用位移通配
            "***" // mov rdx, rax
            "***"; // cmp ebx, 0FFFFFFFFh
    static_assert(sizeof(kKeyboardBytes) == sizeof(kKeyboardMask) - 1, "Keyboard AOB length");
    inline constexpr Signature kKeyboard{kKeyboardBytes, kKeyboardMask, 5};

    // 指针/相对视角事件入口
    inline constexpr BYTE kMotionBytes[] = {
        0x40, 0x53, // push rbx
        0x55, // push rbp
        0x56, // push rsi
        0x57, // push rdi
        0x41, 0x54, // push r12
        0x41, 0x56, // push r14
        0x41, 0x57, // push r15
        0x48, 0x81, 0xEC, 0x00, 0x00, 0x00, 0x00, // sub rsp, 0A0h
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:__security_cookie ; RIP disp32 通配
        0x48, 0x33, 0xC4, // xor rax, rsp
        0x48, 0x89, 0x84, 0x24, 0x00, 0x00, 0x00, 0x00, // mov [rsp+0D8h+var_48], rax
        0x4D, 0x63, 0xE1, // movsxd r12, r9d
        0x45, 0x8B, 0xF8, // mov r15d, r8d
        0x44, 0x8B, 0xF2, // mov r14d, edx
        0x8B, 0xE9, // mov ebp, ecx
        0xE8, 0x00, 0x00, 0x00, 0x00, // call native_target ; 相对分支/调用位移通配
        0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, // mov rcx, cs:native_target; this ; RIP disp32 通配
        0xE8, 0x00, 0x00, 0x00, 0x00,
        // call ?AddRef@_AfxBindStatusCallback@@UEAAKXZ; _AfxBindStatusCallback::AddRef(void) ; 相对分支/调用位移通配
        0x84, 0xC0, // test al, al
        0x0F, 0x85, 0x00, 0x00, 0x00, 0x00, // jnz native_target ; 相对分支/调用位移通配
    };
    inline constexpr char kMotionMask[] =
            "**" // push rbx
            "*" // push rbp
            "*" // push rsi
            "*" // push rdi
            "**" // push r12
            "**" // push r14
            "**" // push r15
            "***????" // sub rsp, 0A0h
            "***????" // mov rax, cs:__security_cookie ; RIP disp32 通配
            "***" // xor rax, rsp
            "****????" // mov [rsp+0D8h+var_48], rax
            "***" // movsxd r12, r9d
            "***" // mov r15d, r8d
            "***" // mov r14d, edx
            "**" // mov ebp, ecx
            "*????" // call native_target ; 相对分支/调用位移通配
            "***????" // mov rcx, cs:native_target; this ; RIP disp32 通配
            "*????" // call ?AddRef@_AfxBindStatusCallback@@UEAAKXZ; _AfxBindStatusCallback::AddRef(void) ; 相对分支/调用位移通配
            "**" // test al, al
            "**????"; // jnz native_target ; 相对分支/调用位移通配
    static_assert(sizeof(kMotionBytes) == sizeof(kMotionMask) - 1, "Motion AOB length");
    inline constexpr Signature kMotion{kMotionBytes, kMotionMask, 5};

    // 原生光标与鼠标捕获策略入口
    inline constexpr BYTE kPolicyBytes[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp+arg_8], rbx
        0x48, 0x89, 0x6C, 0x24, 0x00, // mov [rsp+arg_10], rbp
        0x48, 0x89, 0x74, 0x24, 0x00, // mov [rsp+arg_18], rsi
        0x57, // push rdi
        0x48, 0x83, 0xEC, 0x00, // sub rsp, 20h
        0x48, 0x8B, 0xD9, // mov rbx, rcx
        0x48, 0x63, 0x81, 0xF4, 0x04, 0x00, 0x00, // movsxd rax, dword ptr [rcx+4F4h]
        0x33, 0xFF, // xor edi, edi
        0x83, 0xF8, 0xFF, // cmp eax, 0FFFFFFFFh
        0x74, 0x00, // jz short native_target ; 相对分支/调用位移通配
        0x48, 0x8B, 0x8C, 0xC1, 0x00, 0x00, 0x00, 0x00, // mov rcx, [rcx+rax*8+3E8h]
        0xEB, 0x00, // jmp short native_target ; 相对分支/调用位移通配
        0x48, 0x63, 0x81, 0xF0, 0x04, 0x00, 0x00, // movsxd rax, dword ptr [rcx+4F0h]
        0x85, 0xC0, // test eax, eax
        0x78, 0x00, // js short native_target ; 相对分支/调用位移通配
        0x48, 0x8B, 0x8C, 0xC1, 0x00, 0x00, 0x00, 0x00, // mov rcx, [rcx+rax*8+3E8h]
        0xEB, 0x00, // jmp short native_target ; 相对分支/调用位移通配
        0x48, 0x8B, 0xCF, // mov rcx, rdi
        0x48, 0x8B, 0x01, // mov rax, [rcx]
    };
    inline constexpr char kPolicyMask[] =
            "****?" // mov [rsp+arg_8], rbx
            "****?" // mov [rsp+arg_10], rbp
            "****?" // mov [rsp+arg_18], rsi
            "*" // push rdi
            "***?" // sub rsp, 20h
            "***" // mov rbx, rcx
            "*******" // movsxd rax, dword ptr [rcx+4F4h]
            "**" // xor edi, edi
            "***" // cmp eax, 0FFFFFFFFh
            "*?" // jz short native_target ; 相对分支/调用位移通配
            "****????" // mov rcx, [rcx+rax*8+3E8h]
            "*?" // jmp short native_target ; 相对分支/调用位移通配
            "*******" // movsxd rax, dword ptr [rcx+4F0h]
            "**" // test eax, eax
            "*?" // js short native_target ; 相对分支/调用位移通配
            "****????" // mov rcx, [rcx+rax*8+3E8h]
            "*?" // jmp short native_target ; 相对分支/调用位移通配
            "***" // mov rcx, rdi
            "***"; // mov rax, [rcx]
    static_assert(sizeof(kPolicyBytes) == sizeof(kPolicyMask) - 1, "Policy AOB length");
    inline constexpr Signature kPolicy{kPolicyBytes, kPolicyMask, 5};

    // 视角平滑历史消费入口
    inline constexpr BYTE kSmoothBytes[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp+arg_0], rbx
        0x56, // push rsi
        0x57, // push rdi
        0x41, 0x56, // push r14
        0x48, 0x81, 0xEC, 0x00, 0x00, 0x00, 0x00, // sub rsp, 0D0h
        0x48, 0x8B, 0xD9, // mov rbx, rcx
        0xE8, 0x00, 0x00, 0x00, 0x00, // call native_target ; 相对分支/调用位移通配
        0x80, 0x78, 0x34, 0x00, // cmp byte ptr [rax+34h], 0
        0x74, 0x00, // jz short native_target ; 相对分支/调用位移通配
        0x8B, 0x43, 0x2C, // mov eax, [rbx+2Ch]
        0x33, 0xFF, // xor edi, edi
        0x89, 0x43, 0x34, // mov [rbx+34h], eax
        0x8B, 0x43, 0x30, // mov eax, [rbx+30h]
        0x89, 0x43, 0x38, // mov [rbx+38h], eax
        0xE9, 0x00, 0x00, 0x00, 0x00, // jmp native_target ; 相对分支/调用位移通配
        0x80, 0xBB, 0xC4, 0x00, 0x00, 0x00, 0x00, // cmp byte ptr [rbx+0C4h], 0
        0x0F, 0x29, 0xB4, 0x24, 0x00, 0x00, 0x00, 0x00, // movaps [rsp+0E8h+var_28], xmm6
        0x0F, 0x29, 0xBC, 0x24, 0x00, 0x00, 0x00, 0x00, // movaps [rsp+0E8h+var_38], xmm7
    };
    inline constexpr char kSmoothMask[] =
            "****?" // mov [rsp+arg_0], rbx
            "*" // push rsi
            "*" // push rdi
            "**" // push r14
            "***????" // sub rsp, 0D0h
            "***" // mov rbx, rcx
            "*????" // call native_target ; 相对分支/调用位移通配
            "****" // cmp byte ptr [rax+34h], 0
            "*?" // jz short native_target ; 相对分支/调用位移通配
            "***" // mov eax, [rbx+2Ch]
            "**" // xor edi, edi
            "***" // mov [rbx+34h], eax
            "***" // mov eax, [rbx+30h]
            "***" // mov [rbx+38h], eax
            "*????" // jmp native_target ; 相对分支/调用位移通配
            "*******" // cmp byte ptr [rbx+0C4h], 0
            "****????" // movaps [rsp+0E8h+var_28], xmm6
            "****????"; // movaps [rsp+0E8h+var_38], xmm7
    static_assert(sizeof(kSmoothBytes) == sizeof(kSmoothMask) - 1, "Smooth AOB length");
    inline constexpr Signature kSmooth{kSmoothBytes, kSmoothMask, 5};

    // CoreCursor 显隐函数入口
    inline constexpr BYTE kSetCursorBytes[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp+arg_0], rbx
        0x57, // push rdi
        0x48, 0x83, 0xEC, 0x00, // sub rsp, 20h
        0x0F, 0xB6, 0xD9, // movzx ebx, cl
        0xE8, 0x00, 0x00, 0x00, 0x00, // call Platform_GetCurrentCoreCursor ; 相对分支/调用位移通配
        0x48, 0x89, 0x44, 0x24, 0x00, // mov [rsp+28h+arg_8], rax
        0x48, 0x85, 0xC0, // test rax, rax
        0x40, 0x0F, 0x95, 0xC7, // setnz dil
        0x48, 0x85, 0xC0, // test rax, rax
        0x74, 0x00, // jz short native_target ; 相对分支/调用位移通配
        0x48, 0x8B, 0x10, // mov rdx, [rax]
        0x48, 0x8B, 0xC8, // mov rcx, rax
        0xFF, 0x52, 0x10, // call qword ptr [rdx+10h]
        0x40, 0x3A, 0xDF, // cmp bl, dil
        0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz native_target ; 相对分支/调用位移通配
        0x84, 0xDB, // test bl, bl
        0x75, 0x00, // jnz short native_target ; 相对分支/调用位移通配
        0xFF, 0x15, 0x00, 0x00, 0x00, 0x00,
        // call cs:?GetWCPInputManagerManaged@WCPToolkit@@YAPEAVIWCPInputManagerManaged@1@XZ; WCPToolkit::GetWCPInputManagerManaged(void) ; RIP disp32 通配
        0x4C, 0x8B, 0x00, // mov r8, [rax]
        0x33, 0xD2, // xor edx, edx
        0x48, 0x8B, 0xC8, // mov rcx, rax
        0x41, 0xFF, 0x10, // call qword ptr [r8]
    };
    inline constexpr char kSetCursorMask[] =
            "****?" // mov [rsp+arg_0], rbx
            "*" // push rdi
            "***?" // sub rsp, 20h
            "***" // movzx ebx, cl
            "*????" // call Platform_GetCurrentCoreCursor ; 相对分支/调用位移通配
            "****?" // mov [rsp+28h+arg_8], rax
            "***" // test rax, rax
            "****" // setnz dil
            "***" // test rax, rax
            "*?" // jz short native_target ; 相对分支/调用位移通配
            "***" // mov rdx, [rax]
            "***" // mov rcx, rax
            "***" // call qword ptr [rdx+10h]
            "***" // cmp bl, dil
            "**????" // jz native_target ; 相对分支/调用位移通配
            "**" // test bl, bl
            "*?" // jnz short native_target ; 相对分支/调用位移通配
            "**????"
            // call cs:?GetWCPInputManagerManaged@WCPToolkit@@YAPEAVIWCPInputManagerManaged@1@XZ; WCPToolkit::GetWCPInputManagerManaged(void) ; RIP disp32 通配
            "***" // mov r8, [rax]
            "**" // xor edx, edx
            "***" // mov rcx, rax
            "***"; // call qword ptr [r8]
    static_assert(sizeof(kSetCursorBytes) == sizeof(kSetCursorMask) - 1, "SetCursor AOB length");
    inline constexpr Signature kSetCursor{kSetCursorBytes, kSetCursorMask, 5};

    // CoreCursor 查询函数入口
    inline constexpr BYTE kGetCursorBytes[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp+arg_10], rbx
        0x48, 0x89, 0x74, 0x24, 0x00, // mov [rsp+arg_18], rsi
        0x57, // push rdi
        0x48, 0x83, 0xEC, 0x00, // sub rsp, 20h
        0x33, 0xF6, // xor esi, esi
        0x89, 0x74, 0x24, 0x00, // mov [rsp+28h+arg_0], esi
        0xFF, 0x15, 0x00, 0x00, 0x00, 0x00,
        // call cs:?GetWCPInputManagerManaged@WCPToolkit@@YAPEAVIWCPInputManagerManaged@1@XZ; WCPToolkit::GetWCPInputManagerManaged(void) ; RIP disp32 通配
        0x48, 0x85, 0xC0, // test rax, rax
        0x74, 0x00, // jz short native_target ; 相对分支/调用位移通配
        0xFF, 0x15, 0x00, 0x00, 0x00, 0x00,
        // call cs:?GetWCPInputManagerManaged@WCPToolkit@@YAPEAVIWCPInputManagerManaged@1@XZ; WCPToolkit::GetWCPInputManagerManaged(void) ; RIP disp32 通配
        0x48, 0x8B, 0x10, // mov rdx, [rax]
        0x48, 0x8B, 0xC8, // mov rcx, rax
        0xFF, 0x52, 0x08, // call qword ptr [rdx+8]
        0x48, 0x8B, 0xD8, // mov rbx, rax
        0x48, 0x89, 0x44, 0x24, 0x00, // mov [rsp+28h+arg_8], rax
        0xBE, 0x01, 0x00, 0x00, 0x00, // mov esi, 1
        0x89, 0x74, 0x24, 0x00, // mov [rsp+28h+arg_0], esi
        0x48, 0x8B, 0xF8, // mov rdi, rax
        0x48, 0x85, 0xC0, // test rax, rax
        0x74, 0x00, // jz short native_target ; 相对分支/调用位移通配
    };
    inline constexpr char kGetCursorMask[] =
            "****?" // mov [rsp+arg_10], rbx
            "****?" // mov [rsp+arg_18], rsi
            "*" // push rdi
            "***?" // sub rsp, 20h
            "**" // xor esi, esi
            "***?" // mov [rsp+28h+arg_0], esi
            "**????"
            // call cs:?GetWCPInputManagerManaged@WCPToolkit@@YAPEAVIWCPInputManagerManaged@1@XZ; WCPToolkit::GetWCPInputManagerManaged(void) ; RIP disp32 通配
            "***" // test rax, rax
            "*?" // jz short native_target ; 相对分支/调用位移通配
            "**????"
            // call cs:?GetWCPInputManagerManaged@WCPToolkit@@YAPEAVIWCPInputManagerManaged@1@XZ; WCPToolkit::GetWCPInputManagerManaged(void) ; RIP disp32 通配
            "***" // mov rdx, [rax]
            "***" // mov rcx, rax
            "***" // call qword ptr [rdx+8]
            "***" // mov rbx, rax
            "****?" // mov [rsp+28h+arg_8], rax
            "*****" // mov esi, 1
            "***?" // mov [rsp+28h+arg_0], esi
            "***" // mov rdi, rax
            "***" // test rax, rax
            "*?"; // jz short native_target ; 相对分支/调用位移通配
    static_assert(sizeof(kGetCursorBytes) == sizeof(kGetCursorMask) - 1, "GetCursor AOB length");
    inline constexpr Signature kGetCursor{kGetCursorBytes, kGetCursorMask, 5};

    // HUD mouse-button 0/down path: only this cursor query gates native fire.
    // The return-site anchor excludes the separate HUD wheel/UI cursor query.
    inline constexpr BYTE kAutoFireCursorCallBytes[] = {
        0x41, 0x8B, 0x47, 0x10, // mov eax, [r15+10h]; mouse button
        0x85, 0xC0, // test eax, eax
        0x0F, 0x85, 0x00, 0x00, 0x00, 0x00, // jnz native_target
        0x41, 0x38, 0x47, 0x14, // cmp [r15+14h], al; button down
        0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz native_target
        0xE8, 0x00, 0x00, 0x00, 0x00, // call Platform_GetCurrentCoreCursor
        0x48, 0x89, 0x44, 0x24, 0x00, // mov [rsp+arg], rax
        0x48, 0x85, 0xC0, // test rax, rax
        0x40, 0x0F, 0x95, 0xC7, // setnz dil
        0x48, 0x85, 0xC0, // test rax, rax
        0x74, 0x00, // jz native_target
        0x48, 0x8B, 0x10, // mov rdx, [rax]
        0x48, 0x8B, 0xC8, // mov rcx, rax
        0xFF, 0x52, 0x10, // call qword ptr [rdx+10h]; Release
        0x40, 0x84, 0xFF, // test dil, dil
        0x75, 0x00, // jnz native_target; visible cursor clears fire
        0x48, 0x8B, 0x83, 0x00, 0x00, 0x00, 0x00, // mov rax, [rbx+HUD state]
    };
    inline constexpr char kAutoFireCursorCallMask[] =
            "****" // mov eax, [r15+10h]
            "**" // test eax, eax
            "**????" // jnz native_target
            "****" // cmp [r15+14h], al
            "**????" // jz native_target
            "*????" // call Platform_GetCurrentCoreCursor
            "****?" // mov [rsp+arg], rax
            "***" // test rax, rax
            "****" // setnz dil
            "***" // test rax, rax
            "*?" // jz native_target
            "***" // mov rdx, [rax]
            "***" // mov rcx, rax
            "***" // call qword ptr [rdx+10h]
            "***" // test dil, dil
            "*?" // jnz native_target
            "***????"; // mov rax, [rbx+HUD state]
    static_assert(sizeof(kAutoFireCursorCallBytes) == sizeof(kAutoFireCursorCallMask) - 1,
                  "AutoFire cursor-call AOB length");
    inline constexpr Signature kAutoFireCursorCall{
        kAutoFireCursorCallBytes, kAutoFireCursorCallMask, 0
    };
    inline constexpr unsigned kAutoFireCursorCallOffset = 22;
    inline constexpr unsigned kAutoFireCursorReturnOffset = 27;

    // 事件管理器全局槽位
    inline constexpr BYTE kEventManagerBytes[] = {
        0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, // mov rcx, cs:native_target ; RIP disp32 通配
        0xFF, 0x97, 0xA0, 0x00, 0x00, 0x00, // call qword ptr [rdi+0A0h]
        0xE8, 0x00, 0x00, 0x00, 0x00, // call native_target ; 相对分支/调用位移通配
        0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, // mov rcx, cs:native_target ; RIP disp32 通配, 从此指令解码 EventManager
        0xE8, 0x00, 0x00, 0x00, 0x00, // call EventManager_ProcessSubscriptionsAndQueuedEvents ; 相对分支/调用位移通配
        0x48, 0x8B, 0x15, 0x00, 0x00, 0x00, 0x00, // mov rdx, cs:native_target ; RIP disp32 通配
        0x8B, 0x4A, 0x08, // mov ecx, [rdx+8]
        0x85, 0xC9, // test ecx, ecx
        0x74, 0x00, // jz short native_target ; 相对分支/调用位移通配
        0x83, 0xE9, 0x01, // sub ecx, 1
        0x74, 0x00, // jz short native_target ; 相对分支/调用位移通配
        0x83, 0xE9, 0x01, // sub ecx, 1
        0x74, 0x00, // jz short native_target ; 相对分支/调用位移通配
        0x83, 0xE9, 0x01, // sub ecx, 1
        0x74, 0x00, // jz short native_target ; 相对分支/调用位移通配
        0x83, 0xF9, 0x01, // cmp ecx, 1
        0x74, 0x00, // jz short native_target ; 相对分支/调用位移通配
        0x48, 0x8B, 0xCD, // mov rcx, rbp
        0xEB, 0x00, // jmp short native_target ; 相对分支/调用位移通配
        0x48, 0x8B, 0x4A, 0x50, // mov rcx, [rdx+50h]
    };
    inline constexpr char kEventManagerMask[] =
            "***????" // mov rcx, cs:native_target ; RIP disp32 通配
            "******" // call qword ptr [rdi+0A0h]
            "*????" // call native_target ; 相对分支/调用位移通配
            "***????" // mov rcx, cs:native_target ; RIP disp32 通配, 从此指令解码 EventManager
            "*????" // call EventManager_ProcessSubscriptionsAndQueuedEvents ; 相对分支/调用位移通配
            "***????" // mov rdx, cs:native_target ; RIP disp32 通配
            "***" // mov ecx, [rdx+8]
            "**" // test ecx, ecx
            "*?" // jz short native_target ; 相对分支/调用位移通配
            "***" // sub ecx, 1
            "*?" // jz short native_target ; 相对分支/调用位移通配
            "***" // sub ecx, 1
            "*?" // jz short native_target ; 相对分支/调用位移通配
            "***" // sub ecx, 1
            "*?" // jz short native_target ; 相对分支/调用位移通配
            "***" // cmp ecx, 1
            "*?" // jz short native_target ; 相对分支/调用位移通配
            "***" // mov rcx, rbp
            "*?" // jmp short native_target ; 相对分支/调用位移通配
            "****"; // mov rcx, [rdx+50h]
    static_assert(sizeof(kEventManagerBytes) == sizeof(kEventManagerMask) - 1, "EventManager AOB length");
    inline constexpr Anchor kEventManager{{kEventManagerBytes, kEventManagerMask, 0}, 18, 3, 7, 0};

    // Game 单例全局槽位
    inline constexpr BYTE kGameBytes[] = {
        0x40, 0x53, // push rbx
        0x48, 0x83, 0xEC, 0x00, // sub rsp, 20h
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:native_target ; RIP disp32 通配, 从此指令解码 Game
        0x48, 0x85, 0xC0, // test rax, rax
        0x75, 0x00, // jnz short native_target ; 相对分支/调用位移通配
        0xB9, 0x90, 0x0D, 0x00, 0x00, // mov ecx, 0D90h; Size
        0xFF, 0x15, 0x00, 0x00, 0x00, 0x00, // call cs:__imp_malloc ; RIP disp32 通配
        0x48, 0x8B, 0xD8, // mov rbx, rax
        0x48, 0x85, 0xC0, // test rax, rax
        0x74, 0x00, // jz short native_target ; 相对分支/调用位移通配
        0x33, 0xD2, // xor edx, edx; Val
        0x41, 0xB8, 0x90, 0x0D, 0x00, 0x00, // mov r8d, 0D90h; Size
        0x48, 0x8B, 0xC8, // mov rcx, rax; void *
        0xE8, 0x00, 0x00, 0x00, 0x00, // call memset ; 相对分支/调用位移通配
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp+28h+arg_0], rbx
        0x48, 0x85, 0xDB, // test rbx, rbx
        0x74, 0x00, // jz short native_target ; 相对分支/调用位移通配
        0x33, 0xD2, // xor edx, edx; Val
        0x41, 0xB8, 0x90, 0x0D, 0x00, 0x00, // mov r8d, 0D90h; Size
        0x48, 0x8B, 0xCB, // mov rcx, rbx; void *
    };
    inline constexpr char kGameMask[] =
            "**" // push rbx
            "***?" // sub rsp, 20h
            "***????" // mov rax, cs:native_target ; RIP disp32 通配, 从此指令解码 Game
            "***" // test rax, rax
            "*?" // jnz short native_target ; 相对分支/调用位移通配
            "*****" // mov ecx, 0D90h; Size
            "**????" // call cs:__imp_malloc ; RIP disp32 通配
            "***" // mov rbx, rax
            "***" // test rax, rax
            "*?" // jz short native_target ; 相对分支/调用位移通配
            "**" // xor edx, edx; Val
            "******" // mov r8d, 0D90h; Size
            "***" // mov rcx, rax; void *
            "*????" // call memset ; 相对分支/调用位移通配
            "****?" // mov [rsp+28h+arg_0], rbx
            "***" // test rbx, rbx
            "*?" // jz short native_target ; 相对分支/调用位移通配
            "**" // xor edx, edx; Val
            "******" // mov r8d, 0D90h; Size
            "***"; // mov rcx, rbx; void *
    static_assert(sizeof(kGameBytes) == sizeof(kGameMask) - 1, "Game AOB length");
    inline constexpr Anchor kGame{{kGameBytes, kGameMask, 0}, 6, 3, 7, 0};

    // Insert 按住状态锚点，减去逻辑槽位 0x53 得到数组基址
    inline constexpr BYTE kHeldBytes[] = {
        0xFF, 0x15, 0x00, 0x00, 0x00, 0x00, // call cs:__imp__Mtx_unlock ; RIP disp32 通配
        0x0F, 0xB6, 0x05, 0x00, 0x00, 0x00, 0x00, // movzx eax, cs:native_target ; RIP disp32 通配
        0x0F, 0xB6, 0x0D, 0x00, 0x00, 0x00, 0x00, // movzx ecx, cs:native_target ; RIP disp32 通配
        0x80, 0x3D, 0x00, 0x00, 0x00, 0x00, 0x00, // cmp cs:native_target, 0 ; RIP disp32 通配, 从此指令解码 Held
        0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz native_target ; 相对分支/调用位移通配
        0x89, 0xB5, 0x00, 0x00, 0x00, 0x00, // mov [rbp+1330h+var_240], esi
        0x4C, 0x89, 0xB5, 0x00, 0x00, 0x00, 0x00, // mov [rbp+1330h+var_248], r14
        0x66, 0x89, 0xB5, 0x00, 0x00, 0x00, 0x00, // mov [rbp+1330h+var_238], si
        0xC7, 0x85, 0x00, 0x00, 0x00, 0x00, 0x2D, 0x00, 0x00, 0x00, // mov [rbp+1330h+var_234], 2Dh ; '-'
        0xC6, 0x85, 0x00, 0x00, 0x00, 0x00, 0x01, // mov [rbp+1330h+var_230], 1
        0x88, 0x85, 0x00, 0x00, 0x00, 0x00, // mov [rbp+1330h+var_22F], al
    };
    inline constexpr char kHeldMask[] =
            "**????" // call cs:__imp__Mtx_unlock ; RIP disp32 通配
            "***????" // movzx eax, cs:native_target ; RIP disp32 通配
            "***????" // movzx ecx, cs:native_target ; RIP disp32 通配
            "**????*" // cmp cs:native_target, 0 ; RIP disp32 通配, 从此指令解码 Held
            "**????" // jz native_target ; 相对分支/调用位移通配
            "**????" // mov [rbp+1330h+var_240], esi
            "***????" // mov [rbp+1330h+var_248], r14
            "***????" // mov [rbp+1330h+var_238], si
            "**????****" // mov [rbp+1330h+var_234], 2Dh ; '-'
            "**????*" // mov [rbp+1330h+var_230], 1
            "**????"; // mov [rbp+1330h+var_22F], al
    static_assert(sizeof(kHeldBytes) == sizeof(kHeldMask) - 1, "Held AOB length");
    inline constexpr Anchor kHeld{{kHeldBytes, kHeldMask, 0}, 20, 2, 7, -83};

    // Insert 松开沿锚点，减去逻辑槽位 0x53 得到数组基址
    inline constexpr BYTE kTransitionsBytes[] = {
        0xFF, 0x15, 0x00, 0x00, 0x00, 0x00, // call cs:__imp__Mtx_unlock ; RIP disp32 通配
        0x0F, 0xB6, 0x05, 0x00, 0x00, 0x00, 0x00, // movzx eax, cs:native_target ; RIP disp32 通配
        0x0F, 0xB6, 0x0D, 0x00, 0x00, 0x00, 0x00, // movzx ecx, cs:native_target ; RIP disp32 通配
        0x80, 0x3D, 0x00, 0x00, 0x00, 0x00, 0x00, // cmp cs:native_target, 0 ; RIP disp32 通配, 从此指令解码 Transitions
        0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz native_target ; 相对分支/调用位移通配
        0x89, 0xB5, 0x00, 0x00, 0x00, 0x00, // mov [rbp+1330h+var_220], esi
        0x4C, 0x89, 0xB5, 0x00, 0x00, 0x00, 0x00, // mov [rbp+1330h+var_228], r14
        0x66, 0x89, 0xB5, 0x00, 0x00, 0x00, 0x00, // mov [rbp+1330h+var_218], si
        0xC7, 0x85, 0x00, 0x00, 0x00, 0x00, 0x2D, 0x00, 0x00, 0x00, // mov [rbp+1330h+var_214], 2Dh ; '-'
        0xC6, 0x85, 0x00, 0x00, 0x00, 0x00, 0x00, // mov [rbp+1330h+var_210], 0
        0x88, 0x85, 0x00, 0x00, 0x00, 0x00, // mov [rbp+1330h+var_20F], al
    };
    inline constexpr char kTransitionsMask[] =
            "**????" // call cs:__imp__Mtx_unlock ; RIP disp32 通配
            "***????" // movzx eax, cs:native_target ; RIP disp32 通配
            "***????" // movzx ecx, cs:native_target ; RIP disp32 通配
            "**????*" // cmp cs:native_target, 0 ; RIP disp32 通配, 从此指令解码 Transitions
            "**????" // jz native_target ; 相对分支/调用位移通配
            "**????" // mov [rbp+1330h+var_220], esi
            "***????" // mov [rbp+1330h+var_228], r14
            "***????" // mov [rbp+1330h+var_218], si
            "**????****" // mov [rbp+1330h+var_214], 2Dh ; '-'
            "**????*" // mov [rbp+1330h+var_210], 0
            "**????"; // mov [rbp+1330h+var_20F], al
    static_assert(sizeof(kTransitionsBytes) == sizeof(kTransitionsMask) - 1, "Transitions AOB length");
    inline constexpr Anchor kTransitions{{kTransitionsBytes, kTransitionsMask, 0}, 20, 2, 7, -83};

    // 鼠标捕获状态字节
    inline constexpr BYTE kCaptureBytes[] = {
        0x75, 0x00, // jnz short native_target ; 相对分支/调用位移通配
        0x80, 0x3D, 0x00, 0x00, 0x00, 0x00, 0x00, // cmp cs:native_target, 0 ; RIP disp32 通配
        0x75, 0x00, // jnz short native_target ; 相对分支/调用位移通配
        0xC6, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, // mov cs:native_target, 0 ; RIP disp32 通配, 从此指令解码 Capture
        0x84, 0xC0, // test al, al
        0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz native_target ; 相对分支/调用位移通配
        0xC6, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, // mov cs:native_target, 0 ; RIP disp32 通配
        0x48, 0x83, 0xC4, 0x20, // add rsp, 20h
        0x5B, // pop rbx
        0xC3, // retn
        0x80, 0x3D, 0x00, 0x00, 0x00, 0x00, 0x00, // cmp cs:native_target, 0 ; RIP disp32 通配
        0x0F, 0x85, 0x00, 0x00, 0x00, 0x00, // jnz native_target ; 相对分支/调用位移通配
        0xE8, 0x00, 0x00, 0x00, 0x00, // call native_target ; 相对分支/调用位移通配
        0x48, 0x85, 0xC0, // test rax, rax
        0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz native_target ; 相对分支/调用位移通配
        0xE8, 0x00, 0x00, 0x00, 0x00, // call native_target ; 相对分支/调用位移通配
        0x48, 0x8B, 0xD0, // mov rdx, rax
    };
    inline constexpr char kCaptureMask[] =
            "*?" // jnz short native_target ; 相对分支/调用位移通配
            "**????*" // cmp cs:native_target, 0 ; RIP disp32 通配
            "*?" // jnz short native_target ; 相对分支/调用位移通配
            "**????*" // mov cs:native_target, 0 ; RIP disp32 通配, 从此指令解码 Capture
            "**" // test al, al
            "**????" // jz native_target ; 相对分支/调用位移通配
            "**????*" // mov cs:native_target, 0 ; RIP disp32 通配
            "****" // add rsp, 20h
            "*" // pop rbx
            "*" // retn
            "**????*" // cmp cs:native_target, 0 ; RIP disp32 通配
            "**????" // jnz native_target ; 相对分支/调用位移通配
            "*????" // call native_target ; 相对分支/调用位移通配
            "***" // test rax, rax
            "**????" // jz native_target ; 相对分支/调用位移通配
            "*????" // call native_target ; 相对分支/调用位移通配
            "***"; // mov rdx, rax
    static_assert(sizeof(kCaptureBytes) == sizeof(kCaptureMask) - 1, "Capture AOB length");
    inline constexpr Anchor kCapture{{kCaptureBytes, kCaptureMask, 0}, 11, 2, 7, 0};

    // EvKeyboard 虚表地址
    inline constexpr BYTE kKeyboardVtableBytes[] = {
        0x80, 0x79, 0x08, 0x00, // cmp byte ptr [rcx+8], 0
        0x0F, 0x85, 0x00, 0x00, 0x00, 0x00, // jnz native_target ; 相对分支/调用位移通配
        0x33, 0xF6, // xor esi, esi
        0x4C, 0x8D, 0x35, 0x00, 0x00, 0x00, 0x00,
        // lea r14, ??_7EvKeyboard@@6B@; const EvKeyboard::`vftable' ; RIP disp32 通配, 从此指令解码 KeyboardVtable
        0x48, 0x8D, 0x3D, 0x00, 0x00, 0x00, 0x00, // lea rdi, native_target ; RIP disp32 通配
        0x40, 0x38, 0x35, 0x00, 0x00, 0x00, 0x00, // cmp cs:native_target, sil ; RIP disp32 通配
        0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz native_target ; 相对分支/调用位移通配
        0x89, 0x74, 0x24, 0x00, // mov [rsp+1430h+var_1400], esi
        0x4C, 0x89, 0x74, 0x24, 0x00, // mov [rsp+1430h+var_1408], r14
        0x66, 0x89, 0x74, 0x24, 0x00, // mov [rsp+1430h+var_13F8], si
        0xC7, 0x44, 0x24, 0x00, 0x57, 0x00, 0x00, 0x00, // mov [rsp+1430h+var_13F4], 57h ; 'W'
        0xC6, 0x44, 0x24, 0x00, 0x01, // mov [rsp+1430h+var_13F0], 1
        0x0F, 0xB6, 0x05, 0x00, 0x00, 0x00, 0x00, // movzx eax, cs:native_target ; RIP disp32 通配
    };
    inline constexpr char kKeyboardVtableMask[] =
            "****" // cmp byte ptr [rcx+8], 0
            "**????" // jnz native_target ; 相对分支/调用位移通配
            "**" // xor esi, esi
            "***????"
            // lea r14, ??_7EvKeyboard@@6B@; const EvKeyboard::`vftable' ; RIP disp32 通配, 从此指令解码 KeyboardVtable
            "***????" // lea rdi, native_target ; RIP disp32 通配
            "***????" // cmp cs:native_target, sil ; RIP disp32 通配
            "**????" // jz native_target ; 相对分支/调用位移通配
            "***?" // mov [rsp+1430h+var_1400], esi
            "****?" // mov [rsp+1430h+var_1408], r14
            "****?" // mov [rsp+1430h+var_13F8], si
            "***?****" // mov [rsp+1430h+var_13F4], 57h ; 'W'
            "***?*" // mov [rsp+1430h+var_13F0], 1
            "***????"; // movzx eax, cs:native_target ; RIP disp32 通配
    static_assert(sizeof(kKeyboardVtableBytes) == sizeof(kKeyboardVtableMask) - 1, "KeyboardVtable AOB length");
    inline constexpr Anchor kKeyboardVtable{{kKeyboardVtableBytes, kKeyboardVtableMask, 0}, 12, 3, 7, 0};

    // EvMouseButton 虚表地址
    inline constexpr BYTE kMouseVtableBytes[] = {
        0xC6, 0x05, 0x00, 0x00, 0x00, 0x00, 0x01, // mov cs:native_target, 1 ; RIP disp32 通配
        0xC6, 0x05, 0x00, 0x00, 0x00, 0x00, 0x01, // mov cs:native_target, 1 ; RIP disp32 通配
        0xC7, 0x45, 0x00, 0x03, 0x00, 0x00, 0x00, // mov [rbp+var_20], 3
        0x48, 0x8D, 0x05, 0x00, 0x00, 0x00, 0x00,
        // lea rax, ??_7EvMouseButton@@6B@; const EvMouseButton::`vftable' ; RIP disp32 通配, 从此指令解码 MouseVtable
        0x48, 0x89, 0x45, 0x00, // mov [rbp+var_28], rax
        0x33, 0xC0, // xor eax, eax
        0x89, 0x45, 0x00, // mov [rbp+var_18], eax
        0xC6, 0x45, 0x00, 0x01, // mov [rbp+var_14], 1
        0x89, 0x45, 0x00, // mov [rbp+var_12], eax
        0x48, 0x8B, 0x3D, 0x00, 0x00, 0x00, 0x00, // mov rdi, cs:native_target ; RIP disp32 通配
        0x48, 0x8D, 0x1D, 0x00, 0x00, 0x00, 0x00, // lea rbx, native_target ; RIP disp32 通配
        0x48, 0x89, 0x5D, 0x00, // mov [rbp+var_40], rbx
        0x48, 0x8B, 0xCB, // mov rcx, rbx; _Mtx_t
        0xFF, 0x15, 0x00, 0x00, 0x00, 0x00, // call cs:__imp__Mtx_lock ; RIP disp32 通配
        0x85, 0xC0, // test eax, eax
    };
    inline constexpr char kMouseVtableMask[] =
            "**????*" // mov cs:native_target, 1 ; RIP disp32 通配
            "**????*" // mov cs:native_target, 1 ; RIP disp32 通配
            "**?****" // mov [rbp+var_20], 3
            "***????"
            // lea rax, ??_7EvMouseButton@@6B@; const EvMouseButton::`vftable' ; RIP disp32 通配, 从此指令解码 MouseVtable
            "***?" // mov [rbp+var_28], rax
            "**" // xor eax, eax
            "**?" // mov [rbp+var_18], eax
            "**?*" // mov [rbp+var_14], 1
            "**?" // mov [rbp+var_12], eax
            "***????" // mov rdi, cs:native_target ; RIP disp32 通配
            "***????" // lea rbx, native_target ; RIP disp32 通配
            "***?" // mov [rbp+var_40], rbx
            "***" // mov rcx, rbx; _Mtx_t
            "**????" // call cs:__imp__Mtx_lock ; RIP disp32 通配
            "**"; // test eax, eax
    static_assert(sizeof(kMouseVtableBytes) == sizeof(kMouseVtableMask) - 1, "MouseVtable AOB length");
    inline constexpr Anchor kMouseVtable{{kMouseVtableBytes, kMouseVtableMask, 0}, 21, 3, 7, 0};

    // EvGeneric 虚表地址
    inline constexpr BYTE kGenericVtableBytes[] = {
        0x48, 0x3B, 0xD0, // cmp rdx, rax
        0x74, 0x00, // jz short native_target ; 相对分支/调用位移通配
        0xC7, 0x45, 0x00, 0x4A, 0x00, 0x00, 0x00, // mov [rbp+var_48], 4Ah ; 'J'
        0x48, 0x8D, 0x05, 0x00, 0x00, 0x00, 0x00,
        // lea rax, ??_7EvGeneric@@6B@; const EvGeneric::`vftable' ; RIP disp32 通配, 从此指令解码 GenericVtable
        0x48, 0x89, 0x45, 0x00, // mov [rbp+var_50], rax
        0xC7, 0x45, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, // mov [rbp+var_40], 0FFFFFFFFh
        0x48, 0xC7, 0x45, 0x00, 0x00, 0x00, 0x00, 0x00, // mov [rbp+var_38], 0
        0x48, 0x8B, 0x35, 0x00, 0x00, 0x00, 0x00, // mov rsi, cs:native_target ; RIP disp32 通配
        0x4C, 0x8D, 0x35, 0x00, 0x00, 0x00, 0x00, // lea r14, native_target ; RIP disp32 通配
        0x4C, 0x89, 0x75, 0x00, // mov [rbp+var_30], r14
        0x49, 0x8B, 0xCE, // mov rcx, r14; _Mtx_t
        0xFF, 0x15, 0x00, 0x00, 0x00, 0x00, // call cs:__imp__Mtx_lock ; RIP disp32 通配
        0x85, 0xC0, // test eax, eax
        0x74, 0x00, // jz short native_target ; 相对分支/调用位移通配
        0x8B, 0xC8, // mov ecx, eax
        0xFF, 0x15, 0x00, 0x00, 0x00, 0x00,
        // call cs:__imp_?_Throw_C_error@std@@YAXH@Z; std::_Throw_C_error(int) ; RIP disp32 通配
    };
    inline constexpr char kGenericVtableMask[] =
            "***" // cmp rdx, rax
            "*?" // jz short native_target ; 相对分支/调用位移通配
            "**?****" // mov [rbp+var_48], 4Ah ; 'J'
            "***????" // lea rax, ??_7EvGeneric@@6B@; const EvGeneric::`vftable' ; RIP disp32 通配, 从此指令解码 GenericVtable
            "***?" // mov [rbp+var_50], rax
            "**?****" // mov [rbp+var_40], 0FFFFFFFFh
            "***?****" // mov [rbp+var_38], 0
            "***????" // mov rsi, cs:native_target ; RIP disp32 通配
            "***????" // lea r14, native_target ; RIP disp32 通配
            "***?" // mov [rbp+var_30], r14
            "***" // mov rcx, r14; _Mtx_t
            "**????" // call cs:__imp__Mtx_lock ; RIP disp32 通配
            "**" // test eax, eax
            "*?" // jz short native_target ; 相对分支/调用位移通配
            "**" // mov ecx, eax
            "**????"; // call cs:__imp_?_Throw_C_error@std@@YAXH@Z; std::_Throw_C_error(int) ; RIP disp32 通配
    static_assert(sizeof(kGenericVtableBytes) == sizeof(kGenericVtableMask) - 1, "GenericVtable AOB length");
    inline constexpr Anchor kGenericVtable{{kGenericVtableBytes, kGenericVtableMask, 0}, 12, 3, 7, 0};

    // 事件逻辑槽位到原生虚拟键值的映射；这些是输入枚举，不是模块地址。
    inline constexpr unsigned char kLogicalVk[90] = {
        87, 83, 65, 68, 32, 17, 66, 67, 69, 70, // logical 0..9
        71, 72, 73, 74, 75, 76, 77, 78, 79, 80, // logical 10..19
        81, 82, 0, 84, 85, 86, 87, 88, 89, 90, // logical 20..29
        49, 50, 51, 52, 53, 54, 55, 56, 57, 48, // logical 30..39
        97, 98, 99, 100, 101, 102, 103, 104, 105, 96, // logical 40..49
        112, 113, 114, 115, 116, 117, 118, 119, 120, 121, // logical 50..59
        122, 123, 38, 40, 37, 39, 109, 107, 0, 0, // logical 60..69
        0, 0, 27, 13, 16, 0, 0, 0, 0, 0, // logical 70..79
        0, 95, 9, 45, 36, 33, 34, 46, 35, 192, // logical 80..89
    };
}
