#include "ThirdPerson.h"
#include "features.h"
#include "features/common/Bones.h"
#include "memory.h"
#include "utils/DllLogger.h"
#include <Windows.h>
#include <xmmintrin.h> // MSVC SSE compiler intrinsics; no standard library.

// Reuse the retained entry bridge: callbacks drain before DLL unload, while
// disabled native trampolines and their executable relays remain retained.
namespace VisualHookSupport
{
    bool Prepare(void *&handle, uintptr_t entry, const BYTE *expected, SIZE_T span,
                 void *callback);

    bool Enable(void *handle);

    bool Disable(void *handle);

    uintptr_t Native(void *handle);

    uintptr_t Entry(uintptr_t site);

    bool AcquireScenePass(uintptr_t expectedEntry);

    bool ReleaseScenePass();
} // namespace VisualHookSupport

bool ThirdPerson::isEnabled = false;

namespace
{
    // IDA input SHA256
    // edd31292b0a6631c011342d653b0100d36efa793d83922ccc2d72e3316e6b015.
    // CameraSceneNode_BuildViewAndQueueCamera RVA 0xFDC3E0 is a queue reference,
    // NOT the v6 hook target or complete draw scope. v6 hooks its native view
    // builder (vtable+0x2E8) and translates only render outputs. This remains
    // independent of Recoilless' GameCamera_UpdateViewTransform hook.
    constexpr BYTE kPattern[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp+arg_8], rbx
        0x57, // push rdi
        0x48, 0x83, 0xEC, 0x00, // sub rsp, stack_size
        0x48, 0x8B, 0xFA, // mov rdi, rdx
        0x48, 0x8B, 0xD9, // mov rbx, rcx
        0x48, 0x8B, 0x01, // mov rax, [rcx]
        0xFF, 0x90, 0x00, 0x00, 0x00, 0x00, // call [rax+view_builder_slot]
        0x48, 0x8B, 0x8B, 0x00, 0x00, 0x00, 0x00, // mov rcx, [rbx+owner]
        0x48, 0x39, 0x99, 0x00, 0x00, 0x00, 0x00, // cmp [rcx+active_camera], rbx
        0x75, 0x00, // jne inactive_camera
        0x33, 0xD2 // xor edx, edx
    };
    constexpr char kMask[] = "****?" // mov [rsp+arg_8], rbx
            "*" // push rdi
            "***?" // sub rsp, stack_size
            "***" // mov rdi, rdx
            "***" // mov rbx, rcx
            "***" // mov rax, [rcx]
            "**????" // call [rax+view_builder_slot]
            "***????" // mov rcx, [rbx+owner]
            "***????" // cmp [rcx+active_camera], rbx
            "*?" // jne inactive_camera
            "**"; // xor edx, edx
    constexpr SIZE_T kEntrySize = 5; // one whole mov [rsp+disp8], rbx instruction
    static_assert(sizeof(kPattern) == sizeof(kMask) - 1,
                  "ThirdPerson AOB/mask mismatch");
    constexpr float kDistance = 3.0f;
    constexpr float kLift =
            0.0f; // Stay on the native aim axis: no parallel-ray height parallax.
    // Update; IDA 0x7ff6103c19f0; unique in current .text.
    constexpr BYTE kUpdatePattern[] = {
        0x48, 0x89, 0x74, 0x24, 0x00, // mov     [rsp-8+arg_18], rsi
        0x55, // push    rbp
        0x57, // push    rdi
        0x41, 0x56, // push    r14
        0x48, 0x8D, 0x6C, 0x24, 0x00, // lea     rbp, [rsp-47h]
        0x48, 0x81, 0xEC, 0x00, 0x00,
        0x00, 0x00, // sub     rsp, 0E0h
        0x48, 0x8B, 0x05, 0x00, 0x00,
        0x00, 0x00, // mov     rax, cs:__security_cookie
        0x48, 0x33, 0xC4, // xor     rax, rsp
        0x48, 0x89, 0x45, 0x00, // mov     [rbp+57h+var_40], rax
        0x48, 0x8B, 0x41, 0x00, // mov     rax, [rcx+8]
    };
    constexpr char kUpdateMask[] = "****?" // mov     [rsp-8+arg_18], rsi
            "*" // push    rbp
            "*" // push    rdi
            "**" // push    r14
            "****?" // lea     rbp, [rsp-47h]
            "***????" // sub     rsp, 0E0h
            "***????" // mov     rax, cs:__security_cookie
            "***" // xor     rax, rsp
            "***?" // mov     [rbp+57h+var_40], rax
            "***?"; // mov     rax, [rcx+8]
    static_assert(sizeof(kUpdatePattern) == sizeof(kUpdateMask) - 1,
                  "AOB/mask mismatch");

    // Construct; IDA 0x7ff61002b960; unique in current .text.
    constexpr BYTE kConstructPattern[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov     [rsp+arg_8], rbx
        0x48, 0x89, 0x74, 0x24, 0x00, // mov     [rsp+arg_10], rsi
        0x48, 0x89, 0x4C, 0x24, 0x00, // mov     [rsp+arg_0], rcx
        0x57, // push    rdi
        0x48, 0x83, 0xEC, 0x00, // sub     rsp, 20h
        0x8B, 0xDA, // mov     ebx, edx
        0x48, 0x8B, 0xF9, // mov     rdi, rcx
        0xE8, 0x00, 0x00, 0x00, 0x00, // call    sub_7FF610009200
        0x90, // nop
        0x48, 0x8D, 0x05, 0x00, 0x00,
        0x00, 0x00, // lea     rax, ??_7CGameObject@@6B@; const
        // CGameObject::`vftable'
    };
    constexpr char kConstructMask[] =
            "****?" // mov     [rsp+arg_8], rbx
            "****?" // mov     [rsp+arg_10], rsi
            "****?" // mov     [rsp+arg_0], rcx
            "*" // push    rdi
            "***?" // sub     rsp, 20h
            "**" // mov     ebx, edx
            "***" // mov     rdi, rcx
            "*????" // call    sub_7FF610009200
            "*" // nop
            "***????"; // lea     rax, ??_7CGameObject@@6B@; const
    // CGameObject::`vftable'
    static_assert(sizeof(kConstructPattern) == sizeof(kConstructMask) - 1,
                  "AOB/mask mismatch");

    // ComponentFactory; IDA 0x7ff6102ba480; unique in current .text.
    constexpr BYTE kComponentFactoryPattern[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov     [rsp-18h+arg_0], rbx
        0x48, 0x89, 0x74, 0x24, 0x00, // mov     [rsp-18h+arg_10], rsi
        0x55, // push    rbp
        0x57, // push    rdi
        0x41, 0x56, // push    r14
        0x48, 0x8B, 0xEC, // mov     rbp, rsp
        0x48, 0x83, 0xEC, 0x00, // sub     rsp, 30h
        0x4D, 0x8B, 0xF0, // mov     r14, r8
        0x48, 0x8B, 0xFA, // mov     rdi, rdx
        0x33, 0xDB, // xor     ebx, ebx
        0x81, 0xF9, 0x00, 0x00, 0x00, 0x00, // cmp     ecx, 6E6D3554h
    };
    constexpr char kComponentFactoryMask[] =
            "****?" // mov     [rsp-18h+arg_0], rbx
            "****?" // mov     [rsp-18h+arg_10], rsi
            "*" // push    rbp
            "*" // push    rdi
            "**" // push    r14
            "***" // mov     rbp, rsp
            "***?" // sub     rsp, 30h
            "***" // mov     r14, r8
            "***" // mov     rdi, rdx
            "**" // xor     ebx, ebx
            "**????"; // cmp     ecx, 6E6D3554h
    static_assert(sizeof(kComponentFactoryPattern) ==
                  sizeof(kComponentFactoryMask) - 1,
                  "AOB/mask mismatch");

    // AddComponent; IDA 0x7ff61002c3d0; unique in current .text.
    constexpr BYTE kAddComponentPattern[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov     [rsp+arg_10], rbx
        0x57, // push    rdi
        0x48, 0x83, 0xEC, 0x00, // sub     rsp, 30h
        0x48, 0x8B, 0x05, 0x00, 0x00,
        0x00, 0x00, // mov     rax, cs:__security_cookie
        0x48, 0x33, 0xC4, // xor     rax, rsp
        0x48, 0x89, 0x44, 0x24, 0x00, // mov     [rsp+38h+var_10], rax
        0x48, 0x8B, 0xF9, // mov     rdi, rcx
        0x48, 0x89, 0x54, 0x24, 0x00, // mov     [rsp+38h+var_18], rdx
        0x48, 0x81, 0xC1, 0x00, 0x00,
        0x00, 0x00, // add     rcx, 160h
    };
    constexpr char kAddComponentMask[] =
            "****?" // mov     [rsp+arg_10], rbx
            "*" // push    rdi
            "***?" // sub     rsp, 30h
            "***????" // mov     rax, cs:__security_cookie
            "***" // xor     rax, rsp
            "****?" // mov     [rsp+38h+var_10], rax
            "***" // mov     rdi, rcx
            "****?" // mov     [rsp+38h+var_18], rdx
            "***????"; // add     rcx, 160h
    static_assert(sizeof(kAddComponentPattern) == sizeof(kAddComponentMask) - 1,
                  "AOB/mask mismatch");

    // LoadScene; IDA 0x7ff610322b60; unique in current .text.
    constexpr BYTE kLoadScenePattern[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov     [rsp+arg_10], rbx
        0x55, // push    rbp
        0x56, // push    rsi
        0x57, // push    rdi
        0x41, 0x56, // push    r14
        0x41, 0x57, // push    r15
        0x48, 0x83, 0xEC, 0x00, // sub     rsp, 70h
        0x48, 0x8B, 0x05, 0x00, 0x00,
        0x00, 0x00, // mov     rax, cs:__security_cookie
        0x48, 0x33, 0xC4, // xor     rax, rsp
        0x48, 0x89, 0x44, 0x24, 0x00, // mov     [rsp+98h+var_30], rax
        0x4C, 0x8B, 0xD2, // mov     r10, rdx
        0x48, 0x8B, 0xF1, // mov     rsi, rcx
    };
    constexpr char kLoadSceneMask[] = "****?" // mov     [rsp+arg_10], rbx
            "*" // push    rbp
            "*" // push    rsi
            "*" // push    rdi
            "**" // push    r14
            "**" // push    r15
            "***?" // sub     rsp, 70h
            "***????" // mov     rax, cs:__security_cookie
            "***" // xor     rax, rsp
            "****?" // mov     [rsp+98h+var_30], rax
            "***" // mov     r10, rdx
            "***"; // mov     rsi, rcx
    static_assert(sizeof(kLoadScenePattern) == sizeof(kLoadSceneMask) - 1,
                  "AOB/mask mismatch");

    // Appearance; IDA 0x7ff6102d3c00; unique in current .text.
    constexpr BYTE kAppearancePattern[] = {
        0x40, 0x55, // push    rbp
        0x53, // push    rbx
        0x56, // push    rsi
        0x57, // push    rdi
        0x41, 0x54, // push    r12
        0x41, 0x55, // push    r13
        0x41, 0x56, // push    r14
        0x41, 0x57, // push    r15
        0x48, 0x8D, 0x6C, 0x24, 0x00, // lea     rbp, [rsp-17h]
        0x48, 0x81, 0xEC, 0x00, 0x00,
        0x00, 0x00, // sub     rsp, 88h
        0x48, 0x8B, 0x05, 0x00, 0x00,
        0x00, 0x00, // mov     rax, cs:__security_cookie
        0x48, 0x33, 0xC4, // xor     rax, rsp
        0x48, 0x89, 0x45, 0x00, // mov     [rbp+4Fh+var_50], rax
        0x49, 0x8B, 0xD9, // mov     rbx, r9
        0x45, 0x8B, 0xE0, // mov     r12d, r8d
    };
    constexpr char kAppearanceMask[] =
            "**" // push    rbp
            "*" // push    rbx
            "*" // push    rsi
            "*" // push    rdi
            "**" // push    r12
            "**" // push    r13
            "**" // push    r14
            "**" // push    r15
            "****?" // lea     rbp, [rsp-17h]
            "***????" // sub     rsp, 88h
            "***????" // mov     rax, cs:__security_cookie
            "***" // xor     rax, rsp
            "***?" // mov     [rbp+4Fh+var_50], rax
            "***" // mov     rbx, r9
            "***"; // mov     r12d, r8d
    static_assert(sizeof(kAppearancePattern) == sizeof(kAppearanceMask) - 1,
                  "AOB/mask mismatch");

    // Profile; IDA 0x7ff6103608d0; unique in current .text.
    constexpr BYTE kProfilePattern[] = {
        0x80, 0x79, 0x00, 0x00, // cmp     byte ptr [rcx+50h], 0
        0x74, 0x00, // jz      short loc_7FF6103608DF
        0x83, 0x79, 0x00, 0x00, // cmp     dword ptr [rcx+54h], 1
        0x7E, 0x00, // jle     short loc_7FF6103608DF
        0x33, 0xC0, // xor     eax, eax
        0xC3, // retn
        0x4C, 0x8B, 0x1D, 0x00, 0x00, 0x00, 0x00, // mov     r11, cs:manager
        0x45, 0x33, 0xC9, // xor     r9d, r9d
        0x44, 0x8B, 0x91, 0x00, 0x00, 0x00, 0x00, // mov     r10d, [rcx+94h]
        0x45, 0x8B, 0xC1, // mov     r8d, r9d
    };
    constexpr char kProfileMask[] = "**??" // cmp     byte ptr [rcx+50h], 0
            "*?" // jz      short loc_7FF6103608DF
            "**??" // cmp     dword ptr [rcx+54h], 1
            "*?" // jle     short loc_7FF6103608DF
            "**" // xor     eax, eax
            "*" // retn
            "***????" // mov     r11, cs:manager
            "***" // xor     r9d, r9d
            "***????" // mov     r10d, [rcx+94h]
            "***"; // mov     r8d, r9d
    static_assert(sizeof(kProfilePattern) == sizeof(kProfileMask) - 1,
                  "AOB/mask mismatch");

    // StartClip; IDA 0x7ff6103c1290; unique in current .text.
    constexpr BYTE kStartClipPattern[] = {
        0x40, 0x55, // push    rbp
        0x56, // push    rsi
        0x41, 0x55, // push    r13
        0x41, 0x56, // push    r14
        0x48, 0x83, 0xEC, 0x00, // sub     rsp, 28h
        0x83, 0x79, 0x00, 0x00, // cmp     dword ptr [rcx+28h], 0
        0x45, 0x8B, 0xF1, // mov     r14d, r9d
        0x49, 0x63, 0xE8, // movsxd  rbp, r8d
        0x48, 0x8B, 0xF1, // mov     rsi, rcx
        0x4C, 0x63, 0xEA, // movsxd  r13, edx
        0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz      loc_7FF6103C1573
        0x45, 0x85, 0xC0, // test    r8d, r8d
    };
    constexpr char kStartClipMask[] = "**" // push    rbp
            "*" // push    rsi
            "**" // push    r13
            "**" // push    r14
            "***?" // sub     rsp, 28h
            "**??" // cmp     dword ptr [rcx+28h], 0
            "***" // mov     r14d, r9d
            "***" // movsxd  rbp, r8d
            "***" // mov     rsi, rcx
            "***" // movsxd  r13, edx
            "**????" // jz      loc_7FF6103C1573
            "***"; // test    r8d, r8d
    static_assert(sizeof(kStartClipPattern) == sizeof(kStartClipMask) - 1,
                  "AOB/mask mismatch");

    // Definitions; IDA 0x7ff610138603; unique in current .text.
    constexpr BYTE kDefinitionsPattern[] = {
        0x48, 0x8B, 0x0D, 0x00, 0x00,
        0x00, 0x00, // mov     rcx, cs:qword_7FF611C4A918
        0x48, 0x83, 0xC1, 0x00, // add     rcx, 18h
        0xE8, 0x00, 0x00, 0x00, 0x00, // call    sub_7FF6100F9DF0
        0x48, 0x8B, 0x18, // mov     rbx, [rax]
        0x48, 0x8B, 0x53, 0x00, // mov     rdx, [rbx+28h]
        0x48, 0x8B, 0x43, 0x00, // mov     rax, [rbx+30h]
        0x48, 0x2B, 0xC2, // sub     rax, rdx
        0x48, 0x83, 0xE0, 0x00, // and     rax, 0FFFFFFFFFFFFFFFCh
        0x48, 0x83, 0xF8, 0x00, // cmp     rax, 4
    };
    constexpr char kDefinitionsMask[] =
            "***????" // mov     rcx, cs:qword_7FF611C4A918
            "***?" // add     rcx, 18h
            "*????" // call    sub_7FF6100F9DF0
            "***" // mov     rbx, [rax]
            "***?" // mov     rdx, [rbx+28h]
            "***?" // mov     rax, [rbx+30h]
            "***" // sub     rax, rdx
            "***?" // and     rax, 0FFFFFFFFFFFFFFFCh
            "***?"; // cmp     rax, 4
    static_assert(sizeof(kDefinitionsPattern) == sizeof(kDefinitionsMask) - 1,
                  "AOB/mask mismatch");

    // UpdateTree; IDA 0x7ff610f8a710; unique in current .text.
    constexpr BYTE kUpdateTreePattern[] = {
        0x40, 0x55, // push    rbp
        0x56, // push    rsi
        0x48, 0x83, 0xEC, 0x00, // sub     rsp, 28h
        0x48, 0x8B, 0xF2, // mov     rsi, rdx
        0x48, 0x8B, 0xE9, // mov     rbp, rcx
        0x48, 0x85, 0xD2, // test    rdx, rdx
        0x75, 0x00, // jnz     short loc_7FF610F8A72B
        0x33, 0xC0, // xor     eax, eax
        0x48, 0x83, 0xC4, 0x00, // add     rsp, 28h
        0x5E, // pop     rsi
        0x5D, // pop     rbp
        0xC3, // retn
        0x80, 0x79, 0x00, 0x00, // cmp     byte ptr [rcx+4], 0
        0x4C, 0x89, 0x74, 0x24, 0x00, // mov     [rsp+38h+arg_10], r14
    };
    constexpr char kUpdateTreeMask[] = "**" // push    rbp
            "*" // push    rsi
            "***?" // sub     rsp, 28h
            "***" // mov     rsi, rdx
            "***" // mov     rbp, rcx
            "***" // test    rdx, rdx
            "*?" // jnz     short loc_7FF610F8A72B
            "**" // xor     eax, eax
            "***?" // add     rsp, 28h
            "*" // pop     rsi
            "*" // pop     rbp
            "*" // retn
            "**??" // cmp     byte ptr [rcx+4], 0
            "****?"; // mov     [rsp+38h+arg_10], r14
    static_assert(sizeof(kUpdateTreePattern) == sizeof(kUpdateTreeMask) - 1,
                  "AOB/mask mismatch");

    // Native ABI reviewed against the current x64 image; these are not gameplay
    // actors. In-function anchor in NovaSceneManager_CollectAndRenderPass RVA
    // 0x155120. Starts at +0x39, beyond the shared frame detour. Resolve the entry
    // via unwind metadata.
    constexpr BYTE kPassPattern[] = {
        0x41, 0x0F, 0xB6, 0xF8, // movzx edi, r8b
        0x48, 0x8B, 0xF2, // mov rsi, rdx
        0x4C, 0x8B, 0xF9, // mov r15, rcx
        0x33, 0xDB, // xor ebx, ebx
        0x89, 0x1D, 0x00, 0x00, 0x00, 0x00, // mov [rip+frame_counter], ebx
        0x48, 0x8B, 0x41, 0x00, // mov rax, [rcx+driver]
        0x48, 0x8B, 0x80, 0x00, 0x00, 0x00, 0x00, // mov rax, [rax+context]
        0x48, 0x89, 0x44, 0x24, 0x00, // mov [rsp+context_slot], rax
        0x48, 0x81, 0xC1, 0x00, 0x00, 0x00, 0x00, // add rcx, queue_offset
        0x4C, 0x8D, 0x44, 0x24, 0x00, // lea r8, [rsp+scratch]
        0x33, 0xD2, // xor edx, edx
        0xE8, 0x00, 0x00, 0x00, 0x00, // call queue_resize
    };
    constexpr char kPassMask[] = "****" // movzx edi, r8b
            "***" // mov rsi, rdx
            "***" // mov r15, rcx
            "**" // xor ebx, ebx
            "**????" // mov [rip+frame_counter], ebx
            "***?" // mov rax, [rcx+driver]
            "***????" // mov rax, [rax+context]
            "****?" // mov [rsp+context_slot], rax
            "***????" // add rcx, queue_offset
            "****?" // lea r8, [rsp+scratch]
            "**" // xor edx, edx
            "*????"; // call queue_resize
    static_assert(sizeof(kPassPattern) == sizeof(kPassMask) - 1,
                  "Pass AOB/mask mismatch");
    using PassFn = uintptr_t(__fastcall *)(uintptr_t, uintptr_t, unsigned char);

    using BuildViewFn = uintptr_t(__fastcall *)(uintptr_t);
    using UpdateFn = uintptr_t(__fastcall *)(uintptr_t, int);
    using ConstructFn = uintptr_t(__fastcall *)(uintptr_t, int);
    using ComponentFactoryFn = uintptr_t(__fastcall *)(uint32_t, uintptr_t,
                                                       uintptr_t);
    using AddComponentFn = uintptr_t(__fastcall *)(uintptr_t, uintptr_t);
    using LoadSceneFn = uintptr_t *(__fastcall *)(uintptr_t *, const char *,
                                                  unsigned char, unsigned char);
    using AppearanceFn = uintptr_t(__fastcall *)(uintptr_t *, const uint32_t *,
                                                 uint32_t, void *, void *);
    using ProfileFn = uintptr_t(__fastcall *)(uintptr_t);
    using StartClipFn = void(__fastcall *)(uintptr_t, int, int, int, float);

    struct TreeUpdate
    {
        float time;
        unsigned char force;
        unsigned char reserved[3];
    };

    using UpdateTreeFn = uintptr_t(__fastcall *)(const TreeUpdate *, uintptr_t);
    using NodeFn = uintptr_t(__fastcall *)(uintptr_t);
    using NodeArgFn = uintptr_t(__fastcall *)(uintptr_t, uintptr_t);
    using NodeVectorFn = uintptr_t(__fastcall *)(uintptr_t, const float *);
    using NodeVisibleFn = uintptr_t(__fastcall *)(uintptr_t, unsigned char);
    using NodeRefFn = uintptr_t(__fastcall *)(uintptr_t, uintptr_t *);
    using DeleteFn = uintptr_t(__fastcall *)(uintptr_t, unsigned char);

    // IDA 0x7ff61013a260; wildcard instruction operands; all-segment unique.
    constexpr BYTE kStateRequestPattern[] = {
        0x45, 0x85, 0xC0, // test
        0x0F, 0x88, 0x00, 0x00, 0x00, 0x00, // js
        0x4C, 0x8B, 0xDC, // mov
        0x57, // push
        0x41, 0x54, // push
        0x48, 0x81, 0xEC, 0x00, 0x00, 0x00, 0x00, // sub
        0x48, 0x8B, 0x81, 0x00, 0x00, 0x00, 0x00, // mov
        0x48, 0x8B, 0xF9, // mov
        0x4D, 0x63, 0xE0, // movsxd
        0x49, 0x89, 0x5B, 0x00, // mov
        0x48, 0xBB, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // mov
        0x44, 0x89, 0x4C, 0x24, 0x00, // mov
    };
    constexpr char kStateRequestMask[] = "***" // test
            "**????" // js
            "***" // mov
            "*" // push
            "**" // push
            "***????" // sub
            "***????" // mov
            "***" // mov
            "***" // movsxd
            "***?" // mov
            "**????????" // mov
            "****?"; // mov
    static_assert(sizeof(kStateRequestPattern) == sizeof(kStateRequestMask) - 1,
                  "AOB/mask mismatch");

    // IDA 0x7ff61013cd50; wildcard instruction operands; all-segment unique.
    constexpr BYTE kBlendInputPattern[] = {
        0x4C, 0x8B, 0xDC, // mov
        0x55, // push
        0x53, // push
        0x56, // push
        0x41, 0x56, // push
        0x49, 0x8D, 0x6B, 0x00, // lea
        0x48, 0x81, 0xEC, 0x00, 0x00, 0x00, 0x00, // sub
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov
        0x48, 0x33, 0xC4, // xor
        0x48, 0x89, 0x45, 0x00, // mov
        0x48, 0x63, 0xC2, // movsxd
        0x49, 0x8B, 0xD8, // mov
        0x48, 0x6B, 0xF0, 0x00, // imul
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov
        0x4C, 0x8B, 0xF1, // mov
        0x48, 0x03, 0xB1, 0x00, 0x00, 0x00, 0x00, // add
    };
    constexpr char kBlendInputMask[] = "***" // mov
            "*" // push
            "*" // push
            "*" // push
            "**" // push
            "***?" // lea
            "***????" // sub
            "***????" // mov
            "***" // xor
            "***?" // mov
            "***" // movsxd
            "***" // mov
            "***?" // imul
            "****?" // mov
            "***" // mov
            "***????"; // add
    static_assert(sizeof(kBlendInputPattern) == sizeof(kBlendInputMask) - 1,
                  "AOB/mask mismatch");

    // IDA 0x7ff61013ea00; wildcard instruction operands; all-segment unique.
    constexpr BYTE kBlendPairPattern[] = {
        0x40, 0x57, // push
        0x4C, 0x8B, 0x99, 0x00, 0x00, 0x00, 0x00, // mov
        0x48, 0x8B, 0xF9, // mov
        0x48, 0x63, 0xC2, // movsxd
        0x4C, 0x8D, 0x14, 0xC0, // lea
        0x45, 0x85, 0xC9, // test
        0x7E, 0x00, // jle
        0xF3, 0x0F, 0x10, 0x0D, 0x00, 0x00, 0x00, 0x00, // movss
        0x47, 0x89, 0x44, 0x93, 0x00, // mov
        0x47, 0x89, 0x4C, 0x93, 0x00, // mov
        0x48, 0x8B, 0x81, 0x00, 0x00, 0x00, 0x00, // mov
        0x66, 0x41, 0x0F, 0x6E, 0xC1, // movd
    };
    constexpr char kBlendPairMask[] = "**" // push
            "***????" // mov
            "***" // mov
            "***" // movsxd
            "****" // lea
            "***" // test
            "*?" // jle
            "****????" // movss
            "****?" // mov
            "****?" // mov
            "***????" // mov
            "*****"; // movd
    static_assert(sizeof(kBlendPairPattern) == sizeof(kBlendPairMask) - 1,
                  "AOB/mask mismatch");

    // IDA 0x7ff61013eb80; wildcard instruction operands; all-segment unique.
    constexpr BYTE kAdvancePairsPattern[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov
        0x57, // push
        0x4C, 0x8B, 0x81, 0x00, 0x00, 0x00, 0x00, // mov
        0x8B, 0xFA, // mov
        0x4C, 0x2B, 0x81, 0x00, 0x00, 0x00, 0x00, // sub
        0x48, 0xB8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, // mov
        0x49, 0xF7, 0xE8, // imul
        0x48, 0x8B, 0xD9, // mov
        0x48, 0xD1, 0xFA, // sar
        0x48, 0x8B, 0xC2, // mov
        0x48, 0xC1, 0xE8, 0x00, // shr
        0x48, 0x03, 0xD0, // add
        0x4C, 0x63, 0xDA, // movsxd
        0x85, 0xD2, // test
        0x0F, 0x8E, 0x00, 0x00, 0x00, 0x00, // jle
        0xF3, 0x0F, 0x10, 0x2D, 0x00, 0x00, 0x00, 0x00, // movss
    };
    constexpr char kAdvancePairsMask[] = "****?" // mov
            "*" // push
            "***????" // mov
            "**" // mov
            "***????" // sub
            "**????????" // mov
            "***" // imul
            "***" // mov
            "***" // sar
            "***" // mov
            "***?" // shr
            "***" // add
            "***" // movsxd
            "**" // test
            "**????" // jle
            "****????"; // movss
    static_assert(sizeof(kAdvancePairsPattern) == sizeof(kAdvancePairsMask) - 1,
                  "AOB/mask mismatch");

    using StateRequestFn = void(__fastcall *)(uintptr_t, int, int, unsigned char,
                                              int);
    using BlendInputFn = uintptr_t(__fastcall *)(uintptr_t, int, const float *);
    using BlendPairFn = uintptr_t(__fastcall *)(uintptr_t, int, int, int);
    using AdvancePairsFn = uintptr_t(__fastcall *)(uintptr_t, int);

    // IDA 0x7ff61013c790; operand-wildcard AOB, all-segment unique.
    constexpr BYTE kPrepareBlendSpacePattern[] = {
        0x40, 0x55, // push    rbp
        0x56, // push    rsi
        0x41, 0x57, // push    r15
        0x48, 0x81, 0xEC, 0x00, 0x00, 0x00, 0x00, // sub     rsp, 80h
        0x45, 0x33, 0xFF, // xor     r15d, r15d
        0x48, 0x89, 0x54, 0x24, 0x00, // mov     [rsp+98h+var_60], rdx
        0x44, 0x88, 0x7A, 0x00, // mov     [rdx+55h], r15b
        0x45, 0x85, 0xC0, // test    r8d, r8d
        0x4C, 0x8B, 0xD2, // mov     r10, rdx
        0x48, 0x89, 0x4C, 0x24, 0x00, // mov     [rsp+98h+var_58], rcx
        0x4C, 0x8B, 0xD9, // mov     r11, rcx
        0x44, 0x89, 0x7C, 0x24, 0x00, // mov     [rsp+98h+var_78], r15d
        0x48, 0x8B, 0x4A, 0x00, // mov     rcx, [rdx+28h]
        0x41, 0x8B, 0xEF, // mov     ebp, r15d
    };
    constexpr char kPrepareBlendSpaceMask[] =
            "**" // push    rbp
            "*" // push    rsi
            "**" // push    r15
            "***????" // sub     rsp, 80h
            "***" // xor     r15d, r15d
            "****?" // mov     [rsp+98h+var_60], rdx
            "***?" // mov     [rdx+55h], r15b
            "***" // test    r8d, r8d
            "***" // mov     r10, rdx
            "****?" // mov     [rsp+98h+var_58], rcx
            "***" // mov     r11, rcx
            "****?" // mov     [rsp+98h+var_78], r15d
            "***?" // mov     rcx, [rdx+28h]
            "***"; // mov     ebp, r15d
    static_assert(sizeof(kPrepareBlendSpacePattern) == sizeof(kPrepareBlendSpaceMask) - 1, "AOB/mask mismatch");
    using PrepareBlendSpaceFn = uintptr_t(__fastcall *)(uintptr_t, uintptr_t, int);

    // IDA 0x7ff610f2c490; all-segment unique, operand-wildcard AOB.
    constexpr BYTE kViewBuildPattern[] = {
        0x48, 0x8B, 0xC4, // mov     rax, rsp
        0x48, 0x89, 0x58, 0x00, // mov     [rax+10h], rbx
        0x48, 0x89, 0x78, 0x00, // mov     [rax+18h], rdi
        0x55, // push    rbp
        0x48, 0x8D, 0x68, 0x00, // lea     rbp, [rax-68h]
        0x48, 0x81, 0xEC, 0x00, 0x00, 0x00, 0x00, // sub     rsp, 160h
        0x0F, 0x29, 0x70, 0x00, // movaps  xmmword ptr [rax-18h], xmm6
        0x0F, 0x29, 0x78, 0x00, // movaps  xmmword ptr [rax-28h], xmm7
        0x44, 0x0F, 0x29, 0x40, 0x00, // movaps  xmmword ptr [rax-38h], xmm8
        0x44, 0x0F, 0x29, 0x48, 0x00, // movaps  xmmword ptr [rax-48h], xmm9
        0x44, 0x0F, 0x29, 0x50, 0x00, // movaps  xmmword ptr [rax-58h], xmm10
        0x44, 0x0F, 0x29, 0x58, 0x00, // movaps  xmmword ptr [rax-68h], xmm11
        0x44, 0x0F, 0x29, 0x60, 0x00, // movaps  xmmword ptr [rax-78h], xmm12
        0x44, 0x0F, 0x29, 0xA8, 0x00, 0x00, 0x00, 0x00, // movaps  xmmword ptr [rax-88h], xmm13
        0x44, 0x0F, 0x29, 0xB0, 0x00, 0x00, 0x00, 0x00, // movaps  xmmword ptr [rax-98h], xmm14
        0x44, 0x0F, 0x29, 0xB8, 0x00, 0x00, 0x00, 0x00, // movaps  xmmword ptr [rax-0A8h], xmm15
        0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov     rax, cs:__security_cookie
        0x48, 0x33, 0xC4, // xor     rax, rsp
        0x48, 0x89, 0x45, 0x00, // mov     [rbp+60h+var_B0], rax
        0xF6, 0x81, 0x00, 0x00, 0x00, 0x00, 0x00, // test    byte ptr [rcx+3C4h], 2
    };
    constexpr char kViewBuildMask[] =
            "***" // mov     rax, rsp
            "***?" // mov     [rax+10h], rbx
            "***?" // mov     [rax+18h], rdi
            "*" // push    rbp
            "***?" // lea     rbp, [rax-68h]
            "***????" // sub     rsp, 160h
            "***?" // movaps  xmmword ptr [rax-18h], xmm6
            "***?" // movaps  xmmword ptr [rax-28h], xmm7
            "****?" // movaps  xmmword ptr [rax-38h], xmm8
            "****?" // movaps  xmmword ptr [rax-48h], xmm9
            "****?" // movaps  xmmword ptr [rax-58h], xmm10
            "****?" // movaps  xmmword ptr [rax-68h], xmm11
            "****?" // movaps  xmmword ptr [rax-78h], xmm12
            "****????" // movaps  xmmword ptr [rax-88h], xmm13
            "****????" // movaps  xmmword ptr [rax-98h], xmm14
            "****????" // movaps  xmmword ptr [rax-0A8h], xmm15
            "***????" // mov     rax, cs:__security_cookie
            "***" // xor     rax, rsp
            "***?" // mov     [rbp+60h+var_B0], rax
            "**?????"; // test    byte ptr [rcx+3C4h], 2
    static_assert(sizeof(kViewBuildPattern) == sizeof(kViewBuildMask) - 1, "AOB/mask mismatch");

    // IDA 0x7ff610a34600; all-segment unique, operand-wildcard AOB.
    constexpr BYTE kFrustumUpdatePattern[] = {
        0x40, 0x57, // push    rdi
        0x48, 0x83, 0xEC, 0x00, // sub     rsp, 20h
        0x48, 0x8B, 0xF9, // mov     rdi, rcx
        0x83, 0xEA, 0x00, // sub     edx, 1
        0x74, 0x00, // jz      short loc_7FF610A34632
        0x83, 0xFA, 0x00, // cmp     edx, 1
        0x75, 0x00, // jnz     short loc_7FF610A3468D
        0x4C, 0x8D, 0x81, 0x00, 0x00, 0x00, 0x00, // lea     r8, [rcx+104h]
        0x48, 0x8D, 0x91, 0x00, 0x00, 0x00, 0x00, // lea     rdx, [rcx+144h]
        0x48, 0x81, 0xC1, 0x00, 0x00, 0x00, 0x00, // add     rcx, 1C4h
        0x48, 0x83, 0xC4, 0x00, // add     rsp, 20h
        0x5F, // pop     rdi
        0xE9, 0x00, 0x00, 0x00, 0x00,
        // jmp     Matrix4_MultiplyColumnMajor; [ThirdPerson skeleton/matrix 2026-10-21] out = left * right, column-major storage; formula out[column*4+row] = sum(left[k*4+row]*right[column*4+k]).
    };
    constexpr char kFrustumUpdateMask[] =
            "**" // push    rdi
            "***?" // sub     rsp, 20h
            "***" // mov     rdi, rcx
            "**?" // sub     edx, 1
            "*?" // jz      short loc_7FF610A34632
            "**?" // cmp     edx, 1
            "*?" // jnz     short loc_7FF610A3468D
            "***????" // lea     r8, [rcx+104h]
            "***????" // lea     rdx, [rcx+144h]
            "***????" // add     rcx, 1C4h
            "***?" // add     rsp, 20h
            "*" // pop     rdi
            "*????";
    // jmp     Matrix4_MultiplyColumnMajor; [ThirdPerson skeleton/matrix 2026-10-21] out = left * right, column-major storage; formula out[column*4+row] = sum(left[k*4+row]*right[column*4+k]).
    static_assert(sizeof(kFrustumUpdatePattern) == sizeof(kFrustumUpdateMask) - 1, "AOB/mask mismatch");

    // IDA 0x7ff610f2cf70; all-segment unique, operand-wildcard AOB.
    constexpr BYTE kFrustumPlanesPattern[] = {
        0x48, 0x89, 0x5C, 0x24, 0x00, // mov     [rsp+arg_0], rbx
        0x57, // push    rdi
        0x48, 0x83, 0xEC, 0x00, // sub     rsp, 50h
        0xF3, 0x0F, 0x10, 0x02, // movss   xmm0, dword ptr [rdx]
        0x41, 0x0F, 0xB6, 0xF8, // movzx   edi, r8b
        0xF3, 0x0F, 0x58, 0x42, 0x00, // addss   xmm0, dword ptr [rdx+0Ch]
        0x0F, 0x29, 0x74, 0x24, 0x00, // movaps  [rsp+58h+var_18], xmm6
        0x48, 0x8B, 0xD9, // mov     rbx, rcx
        0x0F, 0x29, 0x7C, 0x24, 0x00, // movaps  [rsp+58h+var_28], xmm7
        0x44, 0x0F, 0x29, 0x44, 0x24, 0x00, // movaps  [rsp+58h+var_38], xmm8
        0xF3, 0x0F, 0x11, 0x41, 0x00, // movss   dword ptr [rcx+2Ch], xmm0
        0xF3, 0x0F, 0x10, 0x42, 0x00, // movss   xmm0, dword ptr [rdx+10h]
    };
    constexpr char kFrustumPlanesMask[] =
            "****?" // mov     [rsp+arg_0], rbx
            "*" // push    rdi
            "***?" // sub     rsp, 50h
            "****" // movss   xmm0, dword ptr [rdx]
            "****" // movzx   edi, r8b
            "****?" // addss   xmm0, dword ptr [rdx+0Ch]
            "****?" // movaps  [rsp+58h+var_18], xmm6
            "***" // mov     rbx, rcx
            "****?" // movaps  [rsp+58h+var_28], xmm7
            "*****?" // movaps  [rsp+58h+var_38], xmm8
            "****?" // movss   dword ptr [rcx+2Ch], xmm0
            "****?"; // movss   xmm0, dword ptr [rdx+10h]
    static_assert(sizeof(kFrustumPlanesPattern) == sizeof(kFrustumPlanesMask) - 1, "AOB/mask mismatch");

    using FrustumUpdateFn = uintptr_t(__fastcall *)(uintptr_t, int);
    using FrustumPlanesFn = uintptr_t(__fastcall *)(uintptr_t, uintptr_t, unsigned char);

    struct NativeApi
    {
        StateRequestFn stateRequest;
        BlendInputFn blendInput;
        BlendPairFn blendPair;
        AdvancePairsFn advancePairs;
        PrepareBlendSpaceFn prepareBlendSpace;
        FrustumUpdateFn frustumUpdate;
        FrustumPlanesFn frustumPlanes;
        uintptr_t viewBuildEntry;
        ConstructFn construct;
        ComponentFactoryFn componentFactory;
        AddComponentFn addComponent;
        LoadSceneFn loadScene;
        AppearanceFn appearance;
        ProfileFn profile;
        StartClipFn startClip;
        UpdateTreeFn updateTree;
        uintptr_t definitionsSlot, updateEntry;
    };

    NativeApi g_api = {};
    SRWLOCK g_lifecycle = SRWLOCK_INIT;
    SRWLOCK g_proxyLock = SRWLOCK_INIT;
    void *g_render = nullptr;
    uintptr_t g_passEntry = 0;
    void *g_update = nullptr;
    uintptr_t g_localSlot = 0, g_entry = 0;
    bool g_prepared = false;
    volatile LONG g_requested = 0, g_restoreFault = 0, g_diagnosticsSeen = 0;
    const char *g_proxyPhase =
            "idle"; // Only the proxy-lock owner changes this diagnostic value.

    enum Diagnostic : LONG
    {
        HookEntered = 1 << 0,
        MissingWorld = 1 << 1,
        MissingActor = 1 << 2,
        MissingComponent = 1 << 3,
        MissingController = 1 << 4,
        ForeignCamera = 1 << 5,
        NotPlayerView = 1 << 6,
        PlayerNotAlive = 1 << 7,
        NotActiveCamera = 1 << 8,
        UnsupportedEye = 1 << 9,
        InvalidGeometry = 1 << 10,
        Applied = 1 << 11,
        AccessFault = 1 << 12,
        RestoreFault = 1 << 13,
        Installed = 1 << 14,
        InstallFailed = 1 << 15,
        ProxyCreated = 1 << 16,
        ProxyPending = 1 << 17,
        MissingLook = 1 << 18,
        MissingResources = 1 << 19,
        ProxyFault = 1 << 20,
        PassCompleted = 1 << 21,
        VisualPoseReady = 1 << 22,
        VisualPosePending = 1 << 23,
        ProxyInitRejected = 1 << 24,
        MovementPosePending = 1 << 25,
        ProjectionMismatch = 1 << 26,
        NativeFirstPerson = 1 << 27
    };

    bool LogOnce(LONG bit, const char *message)
    {
        const DWORD error = GetLastError();
        const bool first = !(InterlockedOr(&g_diagnosticsSeen, bit) & bit);
        if (first)
            DllLogger::Log("THIRDPERSON", message);
        SetLastError(error);
        return first;
    }

    bool Skip(LONG bit, const char *message)
    {
        LogOnce(bit, message);
        return false;
    }

    void Fault(LONG bit, const char *message)
    {
        LogOnce(bit, message);
        InterlockedExchange(&g_requested, 0);
        InterlockedExchange(
            &g_restoreFault,
            1); // Retain the DLL rather than unload live native references.
    }

    int ProxyException(EXCEPTION_POINTERS *exception)
    {
        const DWORD savedError = GetLastError();
        DllLogger::Log("THIRDPERSON", g_proxyPhase);
        DllLogger::LogCrash("TPFAULT", g_proxyPhase);
        if (exception && exception->ExceptionRecord)
        {
            const EXCEPTION_RECORD *record = exception->ExceptionRecord;
            const uintptr_t instruction =
                    reinterpret_cast<uintptr_t>(record->ExceptionAddress);
            DllLogger::LogAddr("THIRDPERSON", "exception code=", record->ExceptionCode,
                               "");
            DllLogger::LogAddr("THIRDPERSON", "exception instruction=", instruction,
                               "");
            DllLogger::LogCrashAddr("TPFAULT", "code=", record->ExceptionCode, "");
            DllLogger::LogCrashAddr("TPFAULT", "instruction=", instruction, "");
            HMODULE faultModule = nullptr;
            if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                   GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCSTR>(instruction),
                                   &faultModule))
            {
                const uintptr_t rva =
                        instruction - reinterpret_cast<uintptr_t>(faultModule);
                DllLogger::LogAddr("THIRDPERSON", "exception module base=",
                                   reinterpret_cast<uintptr_t>(faultModule), "");
                DllLogger::LogAddr("THIRDPERSON", "exception RVA=", rva, "");
                DllLogger::LogCrashAddr("TPFAULT", "module base=",
                                        reinterpret_cast<uintptr_t>(faultModule), "");
                DllLogger::LogCrashAddr("TPFAULT", "RVA=", rva, "");
            }
            if ((record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION ||
                 record->ExceptionCode == EXCEPTION_IN_PAGE_ERROR) &&
                record->NumberParameters >= 2)
            {
                DllLogger::LogAddr("THIRDPERSON",
                                   "access kind=", record->ExceptionInformation[0], "");
                DllLogger::LogAddr("THIRDPERSON",
                                   "access address=", record->ExceptionInformation[1],
                                   "");
                DllLogger::LogCrashAddr(
                    "TPFAULT", "access kind=", record->ExceptionInformation[0], "");
                DllLogger::LogCrashAddr(
                    "TPFAULT", "access address=", record->ExceptionInformation[1], "");
            }
        }
        SetLastError(savedError);
        return EXCEPTION_EXECUTE_HANDLER;
    }

    uintptr_t Ptr(uintptr_t address)
    {
        uintptr_t value = 0;
        return address && Memory::SafeReadPtr(address, value) ? value : 0;
    }

    template<class Fn>
    Fn Slot(uintptr_t object, SIZE_T offset)
    {
        return reinterpret_cast<Fn>(Ptr(Ptr(object) + offset));
    }

    void ZeroBytes(void *out, SIZE_T size)
    {
        auto *d = static_cast<BYTE *>(out);
        for (SIZE_T i = 0; i < size; ++i)
            d[i] = 0;
    }

    bool IsFinite(float value)
    {
        return value <= 3.402823466e38f && value >= -3.402823466e38f;
    }

    float Abs(float value)
    {
        return value < 0.0f ? -value : value;
    }

    float Sqrt(float value)
    {
        return _mm_cvtss_f32(_mm_sqrt_ss(_mm_set_ss(value)));
    }

    bool ReadVector(uintptr_t address, float *out, SIZE_T count = 3)
    {
        if (Memory::ReadMemoryBlock(address, out, count * sizeof(float)) !=
            count * sizeof(float))
            return false;
        for (SIZE_T i = 0; i < count; ++i)
            if (!IsFinite(out[i]))
                return false;
        return true;
    }

    void WriteVector(uintptr_t address, const float *value)
    {
        auto *p = reinterpret_cast<volatile float *>(address);
        for (int i = 0; i < 3; ++i)
            p[i] = value[i];
    }

    bool EqualText(const char *a, const char *b)
    {
        for (SIZE_T i = 0; i < 192; ++i)
        {
            if (a[i] != b[i])
                return false;
            if (!a[i])
                return true;
        }
        return false;
    }

    bool Contains(const char *a, const char *part)
    {
        for (SIZE_T i = 0; i < 191 && a[i]; ++i)
        {
            SIZE_T j = 0;
            while (i + j < 192 && part[j] && a[i + j] == part[j])
                ++j;
            if (!part[j])
                return true;
        }
        return false;
    }

    bool Append(char *out, SIZE_T capacity, const char *input)
    {
        SIZE_T length = 0;
        while (length < capacity && out[length])
            ++length;
        if (length == capacity)
            return false;
        for (SIZE_T i = 0;; ++i)
        {
            if (length + i >= capacity)
                return false;
            out[length + i] = input[i];
            if (!input[i])
                return true;
        }
    }

    // Read host string storage as bytes. No library string object is constructed in
    // this DLL.
    bool ReadHostText(uintptr_t field, char *out, SIZE_T capacity)
    {
        uintptr_t length = 0, allocated = 0;
        if (!field || !Memory::SafeReadPtr(field + 16, length) ||
            !Memory::SafeReadPtr(field + 24, allocated))
            return false;
        if (!capacity || length >= capacity || length > allocated ||
            (allocated < 16 && length >= 16))
            return false;
        const uintptr_t data = allocated >= 16 ? Ptr(field) : field;
        if (!data || Memory::ReadMemoryBlock(data, out, length + 1) != length + 1)
            return false;
        return out[length] == 0;
    }

    void EmptyHostText(BYTE *field)
    {
        ZeroBytes(field, 32);
        *reinterpret_cast<uintptr_t *>(field + 24) = 15;
    }

    // Scene nodes use a virtual reference-counted base. Match native grab/drop
    // exactly.
    void GrabNode(uintptr_t node)
    {
        const int displacement = *reinterpret_cast<const int *>(Ptr(node + 0x28) + 4);
        InterlockedIncrement(
            reinterpret_cast<volatile LONG *>(node + displacement + 48));
    }

    void DropNode(uintptr_t node)
    {
        if (!node)
            return;
        const int displacement = *reinterpret_cast<const int *>(Ptr(node + 0x28) + 4);
        const uintptr_t base = node + displacement + 40;
        if (InterlockedDecrement(reinterpret_cast<volatile LONG *>(base + 8)) == 0)
        {
            Slot<NodeFn>(base, 8)(base);
            Slot<DeleteFn>(base, 0)(base, 1);
        }
    }

    void Visible(uintptr_t node, bool value)
    {
        Slot<NodeVisibleFn>(node, 0x98)(node, value ? 1 : 0);
    }

    void Detach(uintptr_t node)
    {
        Slot<NodeFn>(node, 0x100)(node);
    }

    void Scene(uintptr_t node, uintptr_t scene)
    {
        Slot<NodeArgFn>(node, 0x208)(node, scene);
    }

    struct LocalView
    {
        uintptr_t world, actor, component, camera, scene, root, animation;
    };

    bool ResolveLocal(LocalView &v)
    {
        v = {};
        v.world = Ptr(g_localSlot);
        const uintptr_t weapons = Ptr(v.world ? v.world + 0x308 : 0);
        v.actor = Ptr(weapons ? weapons + 0x90 : 0);
        const uintptr_t components = Ptr(v.actor ? v.actor + 0x160 : 0);
        v.component = Ptr(components ? components + 0x38 : 0);
        if (!v.actor || !v.component || Ptr(v.component + 8) != v.actor)
            return false;
        const uintptr_t controller = Ptr(v.component + 0x190);
        v.camera = Ptr(controller ? controller + 0x20 : 0);
        v.scene = Ptr(v.camera ? v.camera + 0x148 : 0);
        v.root = Ptr(v.actor + 0xB8);
        v.animation = Ptr(v.actor + 0x180);
        return controller && v.camera && v.scene && v.root && v.animation;
    }

    bool IsLocalPlayerCamera(uintptr_t node, LocalView &v)
    {
        if (!ResolveLocal(v))
            return Skip(MissingComponent, "skip: local PlayerComponent unavailable");
        const uintptr_t controller = Ptr(v.component + 0x190);
        if (!node || node != v.camera || Ptr(v.component + 0x4D8) != node)
            return Skip(ForeignCamera, "skip: not the local bound camera");
        uint32_t phase = 0, flags = 0;
        float hp = 0.0f;
        const uintptr_t health = Ptr(v.actor + 0x1A8);
        if (!Memory::SafeReadInt(controller + 0x150, phase) || phase != 0)
            return Skip(NotPlayerView,
                        "skip: native view mode is not normal player view");
        if (!health || !Memory::SafeReadFloat(health + 0x28, hp) || !IsFinite(hp) ||
            hp <= 34.0f)
            return Skip(PlayerNotAlive, "skip: local actor is not alive");
        if (Ptr(v.scene + 0x228) != node)
            return Skip(NotActiveCamera, "skip: inactive local camera");
        if (!Memory::SafeReadInt(node + 0x160, flags) || (flags & 0x800))
            return Skip(UnsupportedEye, "skip: unsupported AABB camera eye");
        return true;
    }

    bool ReadNativeFirstPerson(const LocalView &v, bool &firstPerson)
    {
        uint8_t aiming = 0;
        uint32_t phase = 0;
        const uintptr_t controller = Ptr(v.component + 0x190);
        if (!controller || !Memory::SafeReadByte(v.component + 0x552, aiming) ||
            aiming > 1 || !Memory::SafeReadInt(controller + 0x150, phase))
            return false;
        // Native Enter/ExitAim write +0x552. Phase4 is the native camera blend;
        // do not displace it or replace its FOV/weapon/scope transition.
        firstPerson = aiming != 0 || phase == 4;
        return true;
    }

    uintptr_t DefinitionPart(int definition, uint32_t tag)
    {
        const uintptr_t manager = Ptr(g_api.definitionsSlot);
        const uintptr_t head = Ptr(manager ? manager + 8 : 0);
        uintptr_t node = Ptr(head ? head + 8 : 0);
        for (unsigned i = 0; i < 96 && node && node != head; ++i)
        {
            uint8_t sentinel = 0;
            uint32_t key = 0;
            if (!Memory::SafeReadByte(node + 25, sentinel) || sentinel ||
                !Memory::SafeReadInt(node + 32, key))
                return 0;
            if (static_cast<int32_t>(key) == definition)
            {
                const uintptr_t begin = Ptr(node + 40), end = Ptr(node + 48);
                if (!begin || end < begin || (end - begin) % 24 || end - begin > 24 * 256)
                    return 0;
                for (uintptr_t row = begin; row < end; row += 24)
                {
                    uint32_t kind = 0;
                    if (!Memory::SafeReadInt(row + 16, kind))
                        return 0;
                    if (kind == tag)
                        return Ptr(row + 8);
                }
                return 0;
            }
            node = Ptr(node + (definition < static_cast<int32_t>(key) ? 0 : 16));
        }
        return 0;
    }

    struct Look
    {
        uint32_t parts[5], playerClass;
        int definition;
    };

    bool ReadLook(const LocalView &v, Look &look)
    {
        const uintptr_t profile = g_api.profile(v.actor);
        if (!profile)
            return Skip(MissingLook, "pending: local appearance profile not ready");
        uint32_t definition = 0;
        if (!Memory::SafeReadInt(v.actor + 0x9C, definition) ||
            !Memory::SafeReadInt(profile + 248, look.playerClass))
            return false;
        // Native multiplayer factories pair these FP/TP definitions. No player
        // lookup.
        look.definition = definition == 290029
                              ? 290012
                              : definition == 1340013
                                    ? 1340014
                                    : 1002;
        bool nonempty = false;
        for (int i = 0; i < 5; ++i)
        {
            uint32_t base = 0, equipped = 0;
            if (!Memory::SafeReadInt(profile + 112 + 4 * i, base) ||
                !Memory::SafeReadInt(profile + 132 + 4 * i, equipped))
                return false;
            look.parts[i] = equipped ? equipped : base;
            nonempty = nonempty || look.parts[i] != 0;
        }
        return nonempty;
    }

    bool SameLook(const Look &a, const Look &b)
    {
        if (a.playerClass != b.playerClass || a.definition != b.definition)
            return false;
        for (int i = 0; i < 5; ++i)
            if (a.parts[i] != b.parts[i])
                return false;
        return true;
    }

    // Depth-first traversal without recursion or an unbounded allocation. Returns
    // false on a broken list.
    bool NextNode(uintptr_t root, uintptr_t current, uintptr_t &next)
    {
        const uintptr_t child = Ptr(current + 0x120);
        if (!child)
            return false;
        if (child != current + 0x120)
        {
            next = child - 0x10;
            return next != current;
        }
        for (unsigned depth = 0; depth < 96; ++depth)
        {
            if (current == root)
            {
                next = 0;
                return true;
            }
            const uintptr_t parent = Ptr(current + 0x118),
                    sibling = Ptr(current + 0x10);
            if (!parent || !sibling || parent == current)
                return false;
            if (sibling != parent + 0x120)
            {
                next = sibling - 0x10;
                return next != current;
            }
            current = parent;
        }
        return false;
    }

    uintptr_t FindNode(uintptr_t root, const char *name)
    {
        uintptr_t node = root;
        for (unsigned i = 0; node && i < 4096; ++i)
        {
            char text[192] = {};
            if (ReadHostText(node + 0x38, text, sizeof(text)) && EqualText(text, name))
                return node;
            if (!NextNode(root, node, node))
                return 0;
        }
        return 0;
    }

    uintptr_t ClipHeader(uintptr_t animation)
    {
        const uintptr_t resourceInterface = Ptr(animation ? animation + 48 : 0);
        const uintptr_t resource =
                Ptr(resourceInterface ? resourceInterface + 136 : 0);
        const uintptr_t data = Ptr(resource);
        const uintptr_t section = Ptr(data ? data + 0x58 : 0);
        const uintptr_t header = Ptr(section ? section + 0x28 : 0);
        return header ? header + 0x54 : 0;
    }

    int FindClip(uintptr_t header, const char *name)
    {
        uint32_t count = 0, rawOffset = 0;
        if (!header || !Memory::SafeReadInt(header, count) || !count ||
            count > 32768 || !Memory::SafeReadInt(header + 4, rawOffset))
            return -1;
        const uintptr_t table = header + 4 + static_cast<int32_t>(rawOffset);
        uint32_t first = 0, last = count;
        while (first < last)
        {
            const uint32_t mid = first + (last - first) / 2;
            char candidate[192] = {};
            const uintptr_t text = Ptr(table + mid * 24);
            if (!text || !Memory::SafeReadString(text, candidate, sizeof(candidate)))
                return -1;
            int compare = 0;
            for (SIZE_T i = 0; i < sizeof(candidate); ++i)
            {
                compare = static_cast<unsigned char>(candidate[i]) -
                          static_cast<unsigned char>(name[i]);
                if (compare || !candidate[i])
                    break;
            }
            if (!compare)
                return static_cast<int>(mid);
            if (compare < 0)
                first = mid + 1;
            else
                last = mid;
        }
        return -1;
    }

    struct SourceAction
    {
        uintptr_t layer;
        uint32_t index;
        float cursor;
        char name[192];
    };

    bool SourceClip(uintptr_t animation, SourceAction &action)
    {
        action = {};
        const uintptr_t begin = Ptr(animation + 56), header = ClipHeader(animation);
        uint32_t layers = 0, count = 0, offset = 0;
        if (!begin || !header || !Memory::SafeReadInt(animation + 40, layers) ||
            !layers || layers > 64 || !Memory::SafeReadInt(header, count) || !count ||
            count > 32768 || !Memory::SafeReadInt(header + 4, offset))
            return false;
        bool found = false;
        int best = -1;
        for (uint32_t i = 0; i < layers; ++i)
        {
            const uintptr_t layer = begin + i * 152;
            uint32_t index = 0, flags = 0;
            float cursor = 0.0f;
            char name[192] = {};
            if (!Memory::SafeReadInt(layer, index) || index >= count ||
                !Memory::SafeReadInt(layer + 88, flags) || (flags & (0x4000 | 0x800)) ||
                ((flags & 0x18000) == 0x10000) ||
                !Memory::SafeReadFloat(layer + 20, cursor) || !IsFinite(cursor))
                continue;
            const uintptr_t record =
                    header + 4 + static_cast<int32_t>(offset) + index * 24;
            if (!Memory::SafeReadString(Ptr(record), name, sizeof(name)))
                continue;
            // Attachment/weapon-only tracks do not override the visible body action.
            if (Contains(name, "_Att_") || Contains(name, "_Grip_") ||
                Contains(name, "_Core_"))
                continue;
            const int priority = Contains(name, "Reload")
                                     ? 2
                                     : (Contains(name, "Shoot") || Contains(name, "Fire"))
                                           ? 1
                                           : 0;
            if (priority <= best)
                continue;
            action.layer = layer;
            action.index = index;
            action.cursor = cursor;
            for (SIZE_T c = 0; c < sizeof(name); ++c)
                action.name[c] = name[c];
            best = priority;
            found = true;
        }
        return found;
    }

    // Clip names are observed in the native TP state definitions; every lookup also
    // verifies the loaded resource. Missing optional clips fall back to a real
    // idle.
    enum Clip : int
    {
        Idle,
        CrouchIdle,
        WalkF,
        WalkB,
        WalkL,
        WalkR,
        WalkFL,
        WalkFR,
        WalkBL,
        WalkBR,
        RunF,
        RunB,
        RunL,
        RunR,
        RunFL,
        RunFR,
        RunBL,
        RunBR,
        SprintF,
        SprintB,
        SprintL,
        SprintR,
        SprintFL,
        SprintFR,
        CrouchF,
        CrouchB,
        CrouchL,
        CrouchR,
        CrouchFL,
        CrouchFR,
        CrouchBL,
        CrouchBR,
        Reload,
        CrouchReload,
        Shoot,
        CrouchShoot,
        ClipCount
    };

    constexpr const char *kClipNames[ClipCount] = {
        "TP_Idle",
        "TP_Idle_Crouch",
        "TP_WalkFront",
        "TP_WalkBack",
        "TP_WalkLeft",
        "TP_WalkRight",
        "TP_Walk_FrontLeft",
        "TP_Walk_FrontRight",
        "TP_WalkBackLeft",
        "TP_WalkBackRight",
        "TP_RunFront",
        "TP_RunBack",
        "TP_RunLeft",
        "TP_RunRight",
        "TP_RunFrontLeft",
        "TP_RunFrontRight",
        "TP_RunBackLeft",
        "TP_RunBackRight",
        "TP_RunSprint_Front",
        "TP_RunSprint_Back",
        "TP_RunSprint_Left",
        "TP_RunSprint_Right",
        "TP_RunSprint_FrontLeft",
        "TP_RunSprint_FrontRight",
        "TP_Walk_CrouchFront",
        "TP_Walk_CrouchBack",
        "TP_Walk_CrouchLeft",
        "TP_Walk_CrouchRight",
        "TP_Walk_CrouchFrontLeft",
        "TP_Walk_CrouchFrontRight",
        "TP_Walk_CrouchBackLeft",
        "TP_Walk_CrouchBackRight",
        "TP_Reload_AssaultRifles",
        "TP_Reload_Crouch_AssaultRifles",
        "TP_Shoot_AssaultRifles",
        "TP_Shoot_Crouch_AssaultRifles"
    };

    struct Proxy
    {
        uintptr_t object, root, animation, motionNode;
        uintptr_t actor, sourceRoot, world;
        uintptr_t states, headgear, weaponRoot;
        int weaponDefinition, moveInput[2], aimInput, lowerPair, movePair, idlePair,
                actionPair;
        int idleLayers[2], actionLayers[2], idleSide, actionSide, idleClip;
        int stateCacheClip, stateCacheState, stateCacheVariant;
        float actionWeight;
        bool moving, backwards;
        Look look;
        alignas(8) BYTE animatedConfig[0xD8];
        float bindMotion[3], bindRotation[4], previousPosition[3], velocity[3];
        int clips[ClipCount], actions[7][4], playing;
        uintptr_t sourceLayer;
        uint32_t sourceIndex;
        DWORD nativeThread;
        float sourceCursor;
        ULONGLONG poseStamp;
        bool constructed, rootOwnedByObject, ready, havePosition, playingLoop;
    };

    Proxy *g_proxy = nullptr;
    volatile LONG64 g_attachedProxyRoot = 0; // Published for Chams; see ThirdPerson::AttachedProxyRoot.
    // Display-only value snapshot. Never expose a scene pointer to the ESP thread.
    // Lock order: proxy -> skeleton collector (released) -> visual frame.
    // Readers take only visualFrameLock; gameplay collectors never redirect here.
    struct VisualFrame
    {
        SkeletonSnapshot skeleton;
        float matrix[16];
        uintptr_t actor, sourceRoot, world;
        ULONGLONG stamp;
        bool ready, firstPerson;
    };

    SRWLOCK g_visualFrameLock = SRWLOCK_INIT;
    VisualFrame g_visualFrame = {};

    void InvalidateVisualFrame()
    {
        AcquireSRWLockExclusive(&g_visualFrameLock);
        g_visualFrame.ready = false;
        ReleaseSRWLockExclusive(&g_visualFrameLock);
    }

    void PublishVisualFrame(const float *projection, bool projectionReady,
                            const LocalView *firstPersonView)
    {
        // Called with proxyLock held, AFTER native drawing and BEFORE camera restore
        // or proxy detachment. Pose and projection describe the same rendered pass.
        VisualFrame frame = {};
        if (firstPersonView)
        {
            LocalView current = {};
            if (ResolveLocal(current) && current.actor == firstPersonView->actor &&
                current.root == firstPersonView->root && current.world == firstPersonView->world &&
                current.scene == firstPersonView->scene &&
                InterlockedCompareExchange(&g_requested, 0, 0))
            {
                frame.actor = current.actor;
                frame.sourceRoot = current.root;
                frame.world = current.world;
                frame.stamp = GetTickCount64();
                frame.ready = frame.firstPerson = true;
            }
        } else if (g_proxy && g_proxy->ready &&
                   Ptr(g_proxy->object + 0xB8) == g_proxy->root &&
                   GetTickCount64() - g_proxy->poseStamp <= 250 &&
                   CollectSceneObjectSkeleton(g_proxy->object, &frame.skeleton) &&
                   IsSkeletonJointValid(frame.skeleton, SKEL_HEAD) &&
                   IsSkeletonJointValid(frame.skeleton, SKEL_PELVIS) && projectionReady &&
                   InterlockedCompareExchange(&g_requested, 0, 0))
        {
            for (unsigned i = 0; i < 16; ++i)
                frame.matrix[i] = projection[i];
            frame.actor = g_proxy->actor;
            frame.sourceRoot = g_proxy->sourceRoot;
            frame.world = g_proxy->world;
            frame.stamp = GetTickCount64();
            frame.ready = true;
        }
        const bool ready = frame.ready;
        AcquireSRWLockExclusive(&g_visualFrameLock);
        g_visualFrame = frame;
        ReleaseSRWLockExclusive(&g_visualFrameLock);
        if (ready && frame.firstPerson)
        {
            LogOnce(NativeFirstPerson, "native first-person view: ADS/camera blend; TP proxy retained");
            return;
        }
        LogOnce(ready ? VisualPoseReady : VisualPosePending,
                ready
                    ? "visual pose: copied TP proxy bones + active pass "
                    "projection; ESP no longer reads local FP skeleton"
                    : "visual pose pending: suppress local FP skeleton fallback");
    }

    ULONGLONG g_retryAfter =
            0; // Protected by g_proxyLock; throttle asset failures.

    bool ComponentMember(uintptr_t object, uintptr_t component, bool &member)
    {
        member = false;
        const uintptr_t begin = Ptr(object + 0x160), end = Ptr(object + 0x168);
        if (end < begin || (end - begin) % 8 || end - begin > 8 * 256 ||
            (!begin && end))
            return false;
        for (uintptr_t row = begin; row < end; row += 8)
        {
            uintptr_t value = 0;
            if (!Memory::SafeReadPtr(row, value))
                return false;
            if (value == component)
                member = true;
        }
        return true;
    }

    void DropAttachment(uintptr_t &node);

    void DestroyProxy()
    {
        InterlockedExchange64(&g_attachedProxyRoot, 0);
        InvalidateVisualFrame();
        Proxy *p = g_proxy;
        if (!p)
            return;
        p->ready = false;
        g_proxyPhase = "destroy.attachments";
        DropAttachment(p->weaponRoot);
        DropAttachment(p->headgear);
        bool stateMember = false;
        if (p->states && !ComponentMember(p->object, p->states, stateMember))
        {
            Fault(ProxyFault,
                  "proxy state-graph ownership unreadable; retaining object");
            return;
        }
        g_proxyPhase = "destroy.unowned-states";
        if (p->states && !stateMember)
            Slot<DeleteFn>(p->states, 0)(p->states, 1);
        bool member = false;
        if (p->animation && !ComponentMember(p->object, p->animation, member))
        {
            Fault(ProxyFault, "proxy component ownership unreadable; retaining object");
            return;
        }
        if (p->root)
        {
            Visible(p->root, false);
            Detach(p->root);
            Scene(p->root, 0); // No stale pointer into a previous map's scene manager.
        }
        // A failed AddComponent may already have appended the component. Determine
        // ownership from the actual native vector, not a flag set after it returned.
        g_proxyPhase = "destroy.unowned-animation";
        if (p->animation && !member)
            Slot<DeleteFn>(p->animation, 0)(p->animation, 1);
        g_proxyPhase = "destroy.game-object";
        if (p->constructed)
            Slot<DeleteFn>(p->object, 0)(
                p->object, 0); // Native members; VirtualAlloc object is not CRT-freed.
        if (p->root && !p->rootOwnedByObject)
            DropNode(p->root);
        if (p->object)
            VirtualFree(reinterpret_cast<void *>(p->object), 0, MEM_RELEASE);
        HeapFree(GetProcessHeap(), 0, p);
        g_proxy = nullptr;
        g_retryAfter = 0;
    }

    // These are value/look-up helpers for OWN native presentation objects only.
    uintptr_t Armory()
    {
        return Ptr(Memory::ResolveAddress(CORE_BASE));
    }

    uintptr_t HeadgearRecord(uint32_t id)
    {
        const uintptr_t db = Armory(), begin = Ptr(db ? db + 592 : 0),
                end = Ptr(db ? db + 600 : 0);
        if (!id || !begin || end < begin || (end - begin) % 152 ||
            end - begin > 152 * 8192)
            return 0;
        for (uintptr_t row = begin; row < end; row += 152)
        {
            uint32_t key = 0;
            if (!Memory::SafeReadInt(row, key))
                return 0;
            if (key == id)
                return row;
        }
        return 0;
    }

    int WorldWeaponDefinition(int firstPersonDefinition)
    {
        const uintptr_t db = Armory(), config = Ptr(db ? db + 744 : 0);
        const uintptr_t begin = Ptr(config ? config + 64 : 0),
                end = Ptr(config ? config + 72 : 0);
        if (!begin || end < begin || (end - begin) % 40 || end - begin > 40 * 8192)
            return -1;
        for (uintptr_t row = begin; row < end; row += 40)
        {
            uint32_t fp = 0, tp = 0;
            if (!Memory::SafeReadInt(row + 20, fp) ||
                !Memory::SafeReadInt(row + 16, tp))
                return -1;
            if (static_cast<int32_t>(fp) == firstPersonDefinition)
                return static_cast<int32_t>(tp);
        }
        return -1;
    }

    uintptr_t CurrentLocalWeapon(const LocalView &v)
    {
        const uintptr_t manager = Ptr(v.world + 0x308);
        if (!manager || Ptr(manager + 0x90) != v.actor)
            return 0;
        uintptr_t weapon = Ptr(manager + 0xE8);
        if (!weapon)
        {
            uint32_t slot = 0, offset = 0;
            if (!Memory::SafeReadInt(manager + 344, slot))
                return 0;
            for (int i = 2; i >= 0; --i)
            {
                uint8_t active = 0;
                if (!Memory::SafeReadByte(manager + 372 + i, active))
                    return 0;
                if (active)
                {
                    if (!Memory::SafeReadInt(manager + 368, offset))
                        return 0;
                    slot = offset + static_cast<uint32_t>(i);
                    break;
                }
            }
            if (slot >= 128)
                return 0;
            const uintptr_t map = Ptr(manager + 328), entries = Ptr(manager + 320);
            uint32_t index = 0;
            if (!map || !entries || !Memory::SafeReadInt(map + slot * 4, index) ||
                index >= 128)
                return 0;
            weapon = Ptr(entries + index * 32 + 8);
        }
        return weapon && Ptr(weapon + 0x648) == v.actor &&
               Ptr(weapon + 0x650) == manager
                   ? weapon
                   : 0;
    }

    void DropAttachment(uintptr_t &node)
    {
        if (!node)
            return;
        const uintptr_t owned = node;
        node = 0; // Do not repeat a partially completed native release after a fault.
        Detach(owned);
        Scene(owned, 0);
        DropNode(
            owned); // Our loader reference; parent releases its separate reference.
    }

    bool AttachOwned(uintptr_t parent, uintptr_t node)
    {
        if (!parent || !node || Ptr(node + 0x118))
            return false;
        uintptr_t reference = node;
        Slot<NodeRefFn>(parent, 0xC8)(parent, &reference);
        return Ptr(node + 0x118) == parent;
    }

    bool CreateHeadgear(Proxy &p)
    {
        const uintptr_t record = HeadgearRecord(p.look.parts[2]);
        if (!record)
            return true; // Zero/unlisted cosmetic has no separate mesh.
        char path[192] = {};
        const uintptr_t head = FindNode(p.root, "Bip01_Head");
        if (!head || !ReadHostText(record + 8, path, sizeof(path)) ||
            !Append(path, sizeof(path), ".bdae"))
            return false;
        g_proxyPhase = "create.headgear.load";
        g_api.loadScene(&p.headgear, path, 1, 0);
        if (!p.headgear)
            return false;
        if (Ptr(p.headgear + 0x118) || p.headgear == p.root)
        {
            const uintptr_t borrowed = p.headgear;
            p.headgear = 0;
            DropNode(
                borrowed); // Loader reference only; never detach an existing scene.
            return false;
        }
        // Matches native headgear_attach normalization before parenting to
        // Bip01_Head.
        g_proxyPhase = "create.headgear.normalize";
        const uintptr_t attach = FindNode(p.headgear, "headgear_attach");
        if (attach)
        {
            const float identity[4] = {0.0f, 0.0f, 0.0f, 1.0f};
            Slot<NodeVectorFn>(attach, 0x160)(attach, identity);
        }
        g_proxyPhase = "create.headgear.attach";
        if (!AttachOwned(head, p.headgear))
            return false;
        Visible(p.headgear, true);
        uint8_t showHead = 1;
        if (!Memory::SafeReadByte(record + 116, showHead))
            return false;
        g_proxyPhase = "create.headgear.base-head-visibility";
        uintptr_t node = p.root;
        for (unsigned visited = 0; node && visited < 4096; ++visited)
        {
            char name[192] = {};
            if (ReadHostText(node + 0x38, name, sizeof(name)) &&
                Contains(name, "_head_A"))
                Visible(node, showHead != 0);
            if (!NextNode(p.root, node, node))
                return false;
        }
        if (node)
            return false;
        return true;
    }

    bool UpdateWeaponVisual(const LocalView &v, Proxy &p)
    {
        const uintptr_t source = CurrentLocalWeapon(v),
                object = Ptr(source ? source + 8 : 0);
        uint32_t definition = 0;
        if (source && (!object || !Memory::SafeReadInt(object + 0x9C, definition)))
            return false;
        const int next =
                object ? WorldWeaponDefinition(static_cast<int32_t>(definition)) : -1;
        if (object && next < 0)
            return Skip(
                MissingResources,
                "pending: current local weapon has no readable FP-to-TP mapping");
        if (next == p.weaponDefinition)
            return true;
        DropAttachment(p.weaponRoot);
        p.weaponDefinition = -1;
        if (next < 0)
            return true;
        const uintptr_t mesh = DefinitionPart(next, 0x42272954);
        char path[192] = {};
        if (!mesh || !ReadHostText(mesh + 8, path, sizeof(path)))
            return false;
        // Native RemotePlayer weapon path uses HandGunHold, not a guessed hand
        // offset.
        const uintptr_t hold = FindNode(p.root, "HandGunHold");
        if (!hold)
            return false;
        g_proxyPhase = "create.weapon.load";
        g_api.loadScene(&p.weaponRoot, path, 1, 0);
        if (!p.weaponRoot)
            return false;
        if (Ptr(p.weaponRoot + 0x118) || p.weaponRoot == p.root ||
            p.weaponRoot == p.headgear)
        {
            const uintptr_t borrowed = p.weaponRoot;
            p.weaponRoot = 0;
            DropNode(borrowed);
            return false;
        }
        const float zero[3] = {}, identity[4] = {0.0f, 0.0f, 0.0f, 1.0f};
        Slot<NodeVectorFn>(p.weaponRoot, 0x170)(p.weaponRoot, zero);
        Slot<NodeVectorFn>(p.weaponRoot, 0x160)(p.weaponRoot, identity);
        g_proxyPhase = "create.weapon.attach";
        if (!AttachOwned(hold, p.weaponRoot))
            return false;
        Visible(p.weaponRoot, true);
        p.weaponDefinition = next;
        return true;
    }

    int GraphName(uintptr_t animation, bool layer, const char *name)
    {
        uint32_t count = 0;
        const uintptr_t begin = Ptr(animation + (layer ? 56 : 64));
        if (!begin || !Memory::SafeReadInt(animation + (layer ? 40 : 44), count) ||
            count > 128)
            return -1;
        for (uint32_t i = 0; i < count; ++i)
        {
            char actual[192] = {};
            if (!ReadHostText(begin + i * (layer ? 152 : 72) + (layer ? 56 : 8), actual,
                              sizeof(actual)))
                return -1;
            if (EqualText(actual, name))
                return static_cast<int>(i);
        }
        return -1;
    }

    int BlendBinding(Proxy &p, uintptr_t offset, uintptr_t stride,
                     const char *name)
    {
        const int node = GraphName(p.animation, false, name);
        const uintptr_t begin = Ptr(p.states + offset),
                end = Ptr(p.states + offset + 8);
        if (node < 0 || !begin || end < begin || (end - begin) % stride ||
            end - begin > stride * 256)
            return -1;
        for (uintptr_t row = begin; row < end; row += stride)
        {
            uint32_t key = 0;
            if (!Memory::SafeReadInt(row, key))
                return -1;
            if (static_cast<int32_t>(key) == node)
                return static_cast<int>((row - begin) / stride);
        }
        return -1;
    }

    bool SetNodeWeight(Proxy &p, const char *name, unsigned child, float value)
    {
        const int index = GraphName(p.animation, false, name);
        if (index < 0 || !IsFinite(value))
            return false;
        const uintptr_t node = Ptr(Ptr(p.animation + 64) + 72 * index);
        const uintptr_t begin = Ptr(node ? node + 80 : 0),
                end = Ptr(node ? node + 88 : 0);
        if (!begin || end < begin || (end - begin) % 4 || child >= (end - begin) / 4)
            return false;
        // This native nonzero-weight count is required; changing only the weight can
        // leave a graph node unevaluated. No other actor's graph is written.
        auto *weight = reinterpret_cast<float *>(begin + child * 4);
        auto *nonzero = reinterpret_cast<int *>(node + 152);
        *nonzero -= *weight != 0.0f;
        *weight = value;
        *nonzero += value != 0.0f;
        return true;
    }

    void FindClipState(Proxy &p, int clip, int &state, int &variant)
    {
        state = variant = -1;
        const uintptr_t header = ClipHeader(p.animation);
        uint32_t count = 0, displacement = 0;
        if (!header || clip < 0 || !Memory::SafeReadInt(header, count) ||
            static_cast<uint32_t>(clip) >= count ||
            !Memory::SafeReadInt(header + 4, displacement))
            return;
        const uintptr_t name =
                Ptr(header + 4 + static_cast<int32_t>(displacement) + clip * 24);
        char wanted[192] = {};
        if (!name || !Memory::SafeReadString(name, wanted, sizeof(wanted)))
            return;
        const uintptr_t config = Ptr(p.states + 400),
                begin = Ptr(config ? config + 64 : 0),
                end = Ptr(config ? config + 72 : 0);
        if (!begin || end < begin || (end - begin) % 136 || end - begin > 136 * 4096)
            return;
        for (uintptr_t row = begin; row < end; row += 136)
        {
            const uintptr_t clips = Ptr(row + 8), clipsEnd = Ptr(row + 16);
            if (clipsEnd < clips || (clipsEnd - clips) % 176 ||
                clipsEnd - clips > 176 * 256)
                return;
            for (uintptr_t entry = clips; entry < clipsEnd; entry += 176)
            {
                char actual[192] = {};
                if (!ReadHostText(entry + 8, actual, sizeof(actual)))
                    return;
                if (EqualText(actual, wanted))
                {
                    state = static_cast<int>((row - begin) / 136);
                    variant = static_cast<int>((entry - clips) / 176);
                    return;
                }
            }
        }
    }

    // Prepare the OWN ATB blend-space points before feeding velocity. An ATB
    // binding starts with configIndex=-1; the native input function then does nothing.
    bool SelectMovementSpace(Proxy &p, int binding, const char *name)
    {
        const uintptr_t begin = Ptr(p.states + 496), end = Ptr(p.states + 504);
        const uintptr_t inputs = Ptr(p.states + 520), inputsEnd = Ptr(p.states + 528);
        if (binding < 0 || !begin || end < begin || (end - begin) % 88 ||
            end - begin > 88 * 256 || !inputs || inputsEnd < inputs ||
            (inputsEnd - inputs) % 44 || static_cast<uintptr_t>(binding) >= (inputsEnd - inputs) / 44)
            return false;
        for (uintptr_t config = begin; config < end; config += 88)
        {
            char actual[192] = {};
            if (!ReadHostText(config, actual, sizeof(actual))) return false;
            if (!EqualText(actual, name)) continue;
            const uintptr_t row = inputs + binding * 44;
            uint32_t variant = 0;
            if (!Memory::SafeReadInt(row + 40, variant)) return false;
            *reinterpret_cast<int *>(row + 20) = static_cast<int>((config - begin) / 88);
            *reinterpret_cast<int *>(row + 32) = -1; // Invalidate cached triangle.
            g_api.prepareBlendSpace(p.states, config, static_cast<int32_t>(variant));
            *reinterpret_cast<unsigned char *>(row + 36) = 1;
            return true;
        }
        return false;
    }

    bool MovementSpaceHasPose(Proxy &p, int binding)
    {
        const uintptr_t begin = Ptr(p.states + 520), end = Ptr(p.states + 528);
        uint32_t graphCount = 0, layerCount = 0, nodeIndex = 0, config = 0;
        if (binding < 0 || !begin || end < begin || (end - begin) % 44 ||
            static_cast<uintptr_t>(binding) >= (end - begin) / 44 ||
            !Memory::SafeReadInt(p.animation + 44, graphCount) || graphCount > 128 ||
            !Memory::SafeReadInt(p.animation + 40, layerCount) || layerCount > 128)
            return false;
        const uintptr_t row = begin + binding * 44;
        if (!Memory::SafeReadInt(row, nodeIndex) || nodeIndex >= graphCount ||
            !Memory::SafeReadInt(row + 20, config) || static_cast<int32_t>(config) < 0)
            return false;
        const uintptr_t node = Ptr(Ptr(p.animation + 64) + nodeIndex * 72);
        const uintptr_t weights = Ptr(node ? node + 80 : 0), layers = Ptr(p.animation + 56);
        if (!weights || Ptr(node + 88) - weights != 16 || !layers) return false;
        float sum = 0.0f;
        for (unsigned i = 0; i < 4; ++i)
        {
            float weight = 0.0f;
            uint32_t layer = 0, clip = 0;
            if (!Memory::SafeReadFloat(weights + i * 4, weight) || !IsFinite(weight) || weight < 0.0f)
                return false;
            sum += weight;
            if (weight > 0.0f &&
                (!Memory::SafeReadInt(row + 4 + i * 4, layer) || layer >= layerCount ||
                 !Memory::SafeReadInt(layers + layer * 152, clip) || static_cast<int32_t>(clip) < 0))
                return false;
        }
        return Abs(sum - 1.0f) < 0.001f;
    }

    bool InitializePresentationGraph(Proxy &p)
    {
        // Do not let native ATB default masks use its unchecked already-bound
        // branch. Bone binding belongs after this configuration, as in the
        // native GameObject configure-all / bind-components lifecycle.
        if (Ptr(p.animation + 0x20))
            return Skip(MissingResources, "pending: TP state graph must precede skeleton bind (init-v7)");
        const uintptr_t config = DefinitionPart(p.look.definition, 0xBDDF7565);
        if (!config)
            return false;
        g_proxyPhase = "create.states.construct";
        p.states = g_api.componentFactory(0xBDDF7565, p.object, config);
        if (!p.states)
            return false;
        g_proxyPhase = "create.states.add-component";
        g_api.addComponent(p.object, p.states);
        if (Ptr(p.states + 408) != p.animation)
            return false;
        g_proxyPhase = "create.states.configure";
        Slot<NodeArgFn>(p.states, 8)(
            p.states, 0); // Native state references + actor.atb statetree.
        *reinterpret_cast<float *>(p.states + 444) = 1.0f;
        g_proxyPhase = "create.states.resolve-bindings";
        p.moveInput[0] = BlendBinding(p, 520, 44, "Move1");
        p.moveInput[1] = BlendBinding(p, 520, 44, "Move2");
        p.aimInput = BlendBinding(p, 520, 44, "PostureAim1");
        p.lowerPair = BlendBinding(p, 616, 36, "LowerBody");
        p.movePair = BlendBinding(p, 616, 36, "MoveRoot");
        p.idlePair = BlendBinding(p, 616, 36, "IdleMoveRoot");
        p.actionPair = BlendBinding(p, 616, 36, "UpperBodyBlender");
        p.idleLayers[0] = GraphName(p.animation, true, "IdleMove1");
        p.idleLayers[1] = GraphName(p.animation, true, "IdleMove2");
        p.actionLayers[0] = GraphName(p.animation, true, "UpBodyAction1");
        p.actionLayers[1] = GraphName(p.animation, true, "UpBodyAction2");
        if (p.moveInput[0] < 0 || p.moveInput[1] < 0 || p.lowerPair < 0 ||
            p.movePair < 0 || p.idlePair < 0 || p.actionPair < 0 ||
            p.idleLayers[0] < 0 || p.idleLayers[1] < 0 || p.actionLayers[0] < 0 ||
            p.actionLayers[1] < 0)
            return false;
        g_proxyPhase = "create.states.select-movement-spaces";
        if (!SelectMovementSpace(p, p.moveInput[0], "DirMoveFrontMP") ||
            !SelectMovementSpace(p, p.moveInput[1], "DirMoveBack"))
            return Skip(MissingResources, "pending: TP movement blend-space configuration unavailable");
        const float idleVelocity[2] = {};
        g_api.blendInput(p.states, p.moveInput[0], idleVelocity);
        g_api.blendInput(p.states, p.moveInput[1], idleVelocity);
        if (!MovementSpaceHasPose(p, p.moveInput[0]) || !MovementSpaceHasPose(p, p.moveInput[1]))
            return Skip(MissingResources, "pending: TP movement channels have no evaluated pose");
        g_proxyPhase = "create.states.default-clips";
        for (int i = 0; i < 2; ++i)
            g_api.startClip(p.animation, p.idleLayers[i], p.clips[Idle], 0x8000, 1.0f);
        p.idleClip = p.clips[Idle];
        p.playing = -1;
        p.moving = p.backwards = false;
        g_proxyPhase = "create.states.default-weights";
        g_api.blendPair(p.states, p.lowerPair, 1, 0);
        g_api.blendPair(p.states, p.movePair, -1, 0);
        g_api.blendPair(p.states, p.idlePair, -1, 0);
        g_api.blendPair(p.states, p.actionPair, -1, 0);
        return true;
    }

    bool LocalMovement(const LocalView &v, const float *worldVelocity, float *local)
    {
        // Both selection paths use the actual native body basis, not a camera
        // eye/target pair that can represent a different render phase or pitch.
        float matrix[16] = {};
        if (!ReadVector(v.root + 0x58, matrix, 16)) return false;
        const float right2 = matrix[0] * matrix[0] + matrix[1] * matrix[1];
        const float forward2 = matrix[4] * matrix[4] + matrix[5] * matrix[5];
        if (!IsFinite(right2) || !IsFinite(forward2) ||
            right2 < 0.000001f || forward2 < 0.000001f)
            return false;
        const float rightLength = Sqrt(right2), forwardLength = Sqrt(forward2);
        const float rx = matrix[0] / rightLength, ry = matrix[1] / rightLength;
        const float fx = matrix[4] / forwardLength, fy = matrix[5] / forwardLength;
        if (Abs(rx * fx + ry * fy) > 0.01f) return false;
        local[0] = worldVelocity[0] * rx + worldVelocity[1] * ry;
        local[1] = worldVelocity[0] * fx + worldVelocity[1] * fy;
        return IsFinite(local[0]) && IsFinite(local[1]);
    }

    void YawQuaternion(float degrees, float *q);

    bool DrivePresentationGraph(const LocalView &v, int delta, int selected,
                                bool loop, bool restart)
    {
        Proxy &p = *g_proxy;
        float velocity[2] = {};
        uint8_t crouch = 0;
        if (!Memory::SafeReadByte(v.component + 0x553, crouch) ||
            !LocalMovement(v, p.velocity, velocity))
            return false;
        const float speed2 = velocity[0] * velocity[0] + velocity[1] * velocity[1];
        // The native blend space uses m/s coordinates and synchronizes clip phases,
        // including the walk/run/sprint transitions, rather than hard eight-way cuts.
        g_proxyPhase = "update.move-blendspace";
        g_api.blendInput(p.states, p.moveInput[0], velocity);
        g_api.blendInput(p.states, p.moveInput[1], velocity);
        g_proxyPhase = "update.move-pair-transitions";
        const bool backwards = velocity[1] < -0.1f;
        if (backwards != p.backwards)
        {
            g_api.blendPair(p.states, p.movePair, backwards ? 1 : -1, 160);
            p.backwards = backwards;
        }
        const bool movementReady = MovementSpaceHasPose(p, p.moveInput[0]) &&
                                   MovementSpaceHasPose(p, p.moveInput[1]);
        if (!movementReady)
            LogOnce(MovementPosePending, "movement pose pending: retaining TP idle instead of blending empty channels");
        const bool moving = !crouch && movementReady && speed2 > (p.moving ? 0.01f : 0.04f);
        if (moving != p.moving)
        {
            g_api.blendPair(p.states, p.lowerPair, moving ? -1 : 1, 160);
            p.moving = moving;
        }
        const int idleClip =
                crouch && loop ? selected : p.clips[crouch ? CrouchIdle : Idle];
        if (idleClip >= 0 && idleClip != p.idleClip)
        {
            p.idleSide ^= 1;
            g_api.startClip(p.animation, p.idleLayers[p.idleSide], idleClip, 0x8000,
                            1.0f);
            g_api.blendPair(p.states, p.idlePair, p.idleSide ? 1 : -1, 160);
            p.idleClip = idleClip;
        }
        g_proxyPhase = "update.upper-body-state";
        bool action = !loop && selected >= 0;
        if (action && (selected != p.playing || restart))
        {
            if (selected != p.stateCacheClip)
            {
                FindClipState(p, selected, p.stateCacheState, p.stateCacheVariant);
                p.stateCacheClip = selected;
            }
            if (p.stateCacheState >= 0)
            {
                p.actionSide ^= 1;
                g_api.stateRequest(p.states, p.actionLayers[p.actionSide],
                                   p.stateCacheState, 1, p.stateCacheVariant);
                g_api.blendPair(p.states, p.actionPair, p.actionSide ? 1 : -1, 100);
            }
            p.playing = selected;
        } else if (!action)
            p.playing = -1;
        action = action && p.stateCacheState >= 0;
        const float step = static_cast<float>(delta > 160 ? 160 : delta) / 160.0f;
        const float wanted = action ? 1.0f : 0.0f;
        if (p.actionWeight < wanted)
            p.actionWeight =
                    p.actionWeight + step < wanted ? p.actionWeight + step : wanted;
        else if (p.actionWeight > wanted)
            p.actionWeight =
                    p.actionWeight - step > wanted ? p.actionWeight - step : wanted;
        g_proxyPhase = "update.body-mixer-weight";
        if (!SetNodeWeight(p, "BodyMixer", 1, p.actionWeight))
            return false;
        // Additive pitch uses the native AimStand blend space (degrees), not rotating
        // the full actor/root and not replacing the local gameplay camera direction.
        g_proxyPhase = "update.additive-aim";
        float pitch = 0.0f;
        if (p.aimInput >= 0 &&
            Memory::SafeReadFloat(v.component + 0x630, pitch) && IsFinite(pitch))
        {
            const float aim[2] = {
                0.0f, pitch < -65.0f
                          ? -65.0f
                          : pitch > 65.0f
                                ? 65.0f
                                : pitch
            };
            g_api.blendInput(p.states, p.aimInput, aim);
            if (!SetNodeWeight(p, "AnimRoot", 2, 1.0f - p.actionWeight))
                return false;
        }
        g_proxyPhase = "update.advance-pair-weights";
        g_api.advancePairs(p.states, delta);
        return UpdateWeaponVisual(v, p);
    }

    bool CreateProxy(const LocalView &v, const Look &look)
    {
        const uintptr_t meshConfig = DefinitionPart(look.definition, 0x42272954);
        const uintptr_t animationConfig = DefinitionPart(look.definition, 0x6E6D3554);
        char meshPath[192] = {}, animationPath[192] = {};
        if (!meshConfig || !animationConfig ||
            !ReadHostText(meshConfig + 8, meshPath, sizeof(meshPath)) ||
            !ReadHostText(animationConfig + 8, animationPath,
                          sizeof(animationPath)) ||
            meshPath[0] != 'T' || meshPath[1] != 'P' || meshPath[2] != '_' ||
            animationPath[0] != 't' || animationPath[1] != 'p' ||
            animationPath[2] != '_')
            return Skip(MissingResources,
                        "pending: TP scene/animation definition unavailable");
        auto *p = static_cast<Proxy *>(
            HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Proxy)));
        if (!p)
            return false;
        g_proxy = p; // Publish partial ownership only under g_proxyLock; cleanup
        // knows each stage.
        p->playing = -1;
        p->weaponDefinition = p->stateCacheClip = p->stateCacheState =
                                                  p->stateCacheVariant = -1;
        p->nativeThread = GetCurrentThreadId();
        p->look = look;
        p->actor = v.actor;
        p->sourceRoot = v.root;
        p->world = v.world;
        p->object = reinterpret_cast<uintptr_t>(
            VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!p->object)
            return false;
        g_proxyPhase = "create.game-object";
        g_api.construct(p->object, look.definition);
        p->constructed = true;
        // Never call the actor factory, SetZone, multiplayer registration, or remote
        // update.
        g_proxyPhase = "create.body-mesh";
        g_api.loadScene(&p->root, meshPath, 1, 0);
        if (!p->root)
            return false;
        if (p->root == v.root || Ptr(p->root + 0x118))
        {
            const uintptr_t borrowed = p->root;
            p->root = 0; // Never hide/detach a scene already used by any live actor.
            DropNode(borrowed);
            return false;
        }
        *reinterpret_cast<uintptr_t *>(p->object + 0xB8) =
                p->root; // Move loader-owned scene reference into our GO.
        p->rootOwnedByObject = true;
        Visible(p->root, false);

        alignas(8) BYTE emptyA[32] = {}, emptyB[32] = {};
        EmptyHostText(emptyA);
        EmptyHostText(emptyB);
        uintptr_t appearanceRoot = p->root;
        GrabNode(appearanceRoot); // Appearance consumes this extra reference and both
        // empty ABI values.
        g_proxyPhase = "create.body-appearance";
        g_api.appearance(&appearanceRoot, look.parts, look.playerClass, emptyA,
                         emptyB);
        if (!CreateHeadgear(*p))
            return Skip(MissingResources,
                        "pending: local headgear asset/attachment unavailable");
        p->motionNode = FindNode(p->root, "motionNode");
        if (p->motionNode && (!ReadVector(p->motionNode + 0xD8, p->bindMotion) ||
                              !ReadVector(p->motionNode + 0xE4, p->bindRotation, 4)))
            return false;

        if (Memory::ReadMemoryBlock(animationConfig, p->animatedConfig,
                                    sizeof(p->animatedConfig)) !=
            sizeof(p->animatedConfig))
            return false;
        // Keep the native actor.atb graph: Move1/2, upper-body masks and additive
        // aim. Strip root-motion extraction/pivot only; the proxy never moves
        // gameplay actors.
        EmptyHostText(p->animatedConfig + 0x50);
        EmptyHostText(p->animatedConfig + 0x70);
        p->animatedConfig[0xD2] = 0; // No completion-driven pooled-actor release.
        g_proxyPhase = "create.animation.construct";
        p->animation = g_api.componentFactory(
            0x6E6D3554, p->object, reinterpret_cast<uintptr_t>(p->animatedConfig));
        if (!p->animation)
            return false;
        g_proxyPhase = "create.animation.add-component";
        g_api.addComponent(p->object, p->animation);
        if (Ptr(p->object + 0x180) != p->animation || Ptr(p->object + 0x1A8))
            return false;
        g_proxyPhase = "create.animation.configure-atb";
        Slot<NodeArgFn>(p->animation, 8)(p->animation, 0);
        uint32_t layers = 0;
        if (!Memory::SafeReadInt(p->animation + 40, layers) || layers < 2 ||
            layers > 128)
            return false;
        g_proxyPhase = "create.animation.resolve-clips";
        const uintptr_t header = ClipHeader(p->animation);
        for (int i = 0; i < ClipCount; ++i)
        {
            char name[192] = {};
            Append(name, sizeof(name), kClipNames[i]);
            Append(name, sizeof(name), "-AUTO_Current_Range");
            p->clips[i] = FindClip(header, name);
        }
        // Names below are observed TP variants, not guessed weapon entity IDs.
        constexpr const char *groups[7] = {
            "AssaultRifles", "Pistols", "MachineGuns",
            "Shotguns", "Snipers", "Launchers",
            "Assault_SMG"
        };
        constexpr const char *prefix[4] = {
            "TP_Reload_", "TP_Reload_Crouch_",
            "TP_Shoot_", "TP_Shoot_Crouch_"
        };
        for (int group = 0; group < 7; ++group)
            for (int action = 0; action < 4; ++action)
            {
                char name[192] = {};
                Append(name, sizeof(name), prefix[action]);
                // Standing shotgun reload uses the observed start clip, not a nonexistent
                // TP_Reload_Shotguns.
                if (group == 3 && action == 0)
                    Append(name, sizeof(name), "Start_");
                Append(name, sizeof(name), groups[group]);
                Append(name, sizeof(name), "-AUTO_Current_Range");
                p->actions[group][action] = FindClip(header, name);
            }
        if (p->clips[Idle] < 0 || p->clips[RunF] < 0)
            return false;
        if (!InitializePresentationGraph(*p))
            return Skip(MissingResources,
                        "pending: native TP graph/state bindings unavailable");
        // ATB StateSet defaults must be configured while animation+0x20 is null.
        // Its mixer-mask requests are then queued at +0x1A0/+0x1A8. The native
        // bind pass validates each mask index before accessing the descriptor;
        // configuring states after this bind would take the unchecked path.
        g_proxyPhase = "create.animation.bind-after-state-mask-queue";
        Slot<NodeFn>(p->animation, 0x10)(p->animation); // Bind ONLY the new skeleton.
        if (Ptr(p->animation + 0x20) != p->root ||
            Ptr(p->animation + 0x1A0) != Ptr(p->animation + 0x1A8))
            return Skip(MissingResources, "pending: TP skeleton bind did not drain queued masks (init-v7)");
        g_proxyPhase = "create.animation.initialize-after-own-states";
        Slot<NodeFn>(p->animation, 0x18)(
            p->animation); // Register receiver only after OWN StateSet exists.
        if (!UpdateWeaponVisual(v, *p))
            return Skip(MissingResources,
                        "pending: local weapon TP definition/HandGunHold unavailable");
        p->playingLoop = true;
        return true;
    }

    // Match the host's Z-axis degree yaw without a math runtime dependency.
    void YawQuaternion(float degrees, float *q)
    {
        while (degrees > 180.0f)
            degrees -= 360.0f;
        while (degrees < -180.0f)
            degrees += 360.0f;
        const float x = degrees * 0.008726646259971648f, x2 = x * x;
        q[0] = q[1] = 0.0f;
        q[2] = x * (1.0f + x2 * (-0.1666666666666667f +
                                 x2 * (0.0083333333333333f +
                                       x2 * (-0.0001984126984127f +
                                             x2 * (0.0000027557319224f -
                                                   x2 * 0.0000000250521084f)))));
        q[3] = 1.0f +
               x2 * (-0.5f + x2 * (0.0416666666666667f +
                                   x2 * (-0.0013888888888889f +
                                         x2 * (0.0000248015873016f +
                                               x2 * (-0.0000002755731922f +
                                                     x2 * 0.0000000020876757f)))));
        const float length = Sqrt(q[2] * q[2] + q[3] * q[3]);
        q[2] /= length;
        q[3] /= length;
    }

    bool PlaceProxy(const LocalView &v)
    {
        float position[3] = {}, yaw = 0.0f, q[4] = {};
        if (!ReadVector(v.actor + 0x58, position) ||
            !Memory::SafeReadFloat(v.actor + 0x6C, yaw) || !IsFinite(yaw) ||
            Abs(yaw) > 100000.0f)
            return false;
        YawQuaternion(yaw, q);
        WriteVector(g_proxy->object + 0x58, position);
        Slot<NodeVectorFn>(g_proxy->root, 0x170)(g_proxy->root, position);
        Slot<NodeVectorFn>(g_proxy->root, 0x160)(g_proxy->root, q);
        return true;
    }

    int SelectClip(const LocalView &v, int delta, bool &loop, bool &restart)
    {
        Proxy &p = *g_proxy;
        float position[3] = {};
        if (!ReadVector(v.actor + 0x58, position))
            return p.clips[Idle];
        if (p.havePosition && delta > 0 && delta <= 250)
        {
            float distance2 = 0.0f;
            for (int i = 0; i < 3; ++i)
            {
                const float d = position[i] - p.previousPosition[i];
                distance2 += d * d;
            }
            for (int i = 0; i < 3; ++i)
            {
                const float measured =
                        distance2 < 4.0f
                            ? (position[i] - p.previousPosition[i]) * (1000.0f / delta)
                            : 0.0f;
                p.velocity[i] = p.velocity[i] * 0.5f + measured * 0.5f;
            }
        }
        for (int i = 0; i < 3; ++i)
            p.previousPosition[i] = position[i];
        p.havePosition = true;
        uint8_t crouch = 0;
        Memory::SafeReadByte(v.component + 0x553,
                             crouch); // Native crouch transition predicate.
        SourceAction source = {};
        SourceClip(v.animation, source);
        const bool reload = Contains(source.name, "Reload");
        const bool shoot =
                Contains(source.name, "Shoot") || Contains(source.name, "Fire");
        restart = (reload || shoot) &&
                  (source.layer != p.sourceLayer || source.index != p.sourceIndex ||
                   source.cursor + 0.01f < p.sourceCursor);
        p.sourceLayer = source.layer;
        p.sourceIndex = source.index;
        p.sourceCursor = source.cursor;
        loop = !reload && !shoot;
        if (reload || shoot)
        {
            int group = 0;
            if (Contains(source.name, "FP_HG"))
                group = 1;
            else if (Contains(source.name, "FP_LMG_"))
                group = 2;
            else if (Contains(source.name, "FP_SG_"))
                group = 3;
            else if (Contains(source.name, "FP_SR_"))
                group = 4;
            else if (Contains(source.name, "FP_RPG_") ||
                     Contains(source.name, "FP_LW_"))
                group = 5;
            else if (Contains(source.name, "FP_SMG_"))
                group = 6;
            const int action = (shoot ? 2 : 0) + (crouch ? 1 : 0);
            return p.actions[group][action];
        }
        const float speed2 =
                p.velocity[0] * p.velocity[0] + p.velocity[1] * p.velocity[1];
        float velocity[2] = {};
        if (!LocalMovement(v, p.velocity, velocity)) return p.clips[Idle];
        const float forward = velocity[1], right = velocity[0];
        if (!IsFinite(speed2) || !IsFinite(forward) || !IsFinite(right))
            return p.clips[Idle];
        if (speed2 < 0.04f)
            return p.clips[crouch ? CrouchIdle : Idle];
        int direction = 0; // forward, back, left, right, front-left, front-right,
        // back-left, back-right
        if (Abs(forward) > Abs(right) * 2.0f)
            direction = forward >= 0.0f ? 0 : 1;
        else if (Abs(right) > Abs(forward) * 2.0f)
            direction = right < 0.0f ? 2 : 3;
        else
            direction =
                    forward >= 0.0f ? (right < 0.0f ? 4 : 5) : (right < 0.0f ? 6 : 7);
        if (crouch)
            return p.clips[CrouchF + direction];
        if (speed2 > 25.0f && direction < 6)
            return p.clips[SprintF + direction];
        return p.clips[(speed2 > 6.25f ? RunF : WalkF) + direction];
    }

    void UpdateProxy(const LocalView &v, int delta)
    {
        if (g_proxy && g_proxy->nativeThread != GetCurrentThreadId())
        {
            g_proxy->ready = false;
            return; // Do not destroy or advance an engine object from a different
            // update thread.
        }
        Look look = {};
        if (!ReadLook(v, look))
        {
            DestroyProxy();
            return;
        }
        if (g_proxy && (g_proxy->actor != v.actor || g_proxy->sourceRoot != v.root ||
                        g_proxy->world != v.world || !SameLook(g_proxy->look, look)))
            DestroyProxy();
        if (InterlockedCompareExchange(&g_restoreFault, 0, 0))
            return;
        if (!g_proxy)
        {
            const ULONGLONG now = GetTickCount64();
            if (now < g_retryAfter)
                return;
            g_retryAfter = now + 1000;
            if (!CreateProxy(v, look))
            {
                LogOnce(ProxyInitRejected, g_proxyPhase);
                DestroyProxy();
                g_retryAfter = now + 1000;
                return;
            }
            g_retryAfter = 0;
        }
        bool loop = true, restart = false;
        int clip = SelectClip(v, delta, loop, restart);
        if (clip < 0)
        {
            clip = g_proxy->clips[Idle];
            loop = true;
            restart = false;
        }
        g_proxyPhase = "update.presentation-graph";
        if (!DrivePresentationGraph(v, delta, clip, loop, restart))
        {
            g_proxy->ready = false;
            return;
        }
        // Advance exactly once per local native animation update, using the native
        // delta. Render only evaluates spatial state; it never advances a second
        // timeline.
        g_proxyPhase = "update.native-animation";
        reinterpret_cast<UpdateFn>(VisualHookSupport::Native(g_update))(
            g_proxy->animation, delta);
        if (g_proxy->motionNode)
        {
            Slot<NodeVectorFn>(g_proxy->motionNode, 0x170)(g_proxy->motionNode,
                                                           g_proxy->bindMotion);
            Slot<NodeVectorFn>(g_proxy->motionNode, 0x160)(g_proxy->motionNode,
                                                           g_proxy->bindRotation);
        }
        g_proxyPhase = "update.place-proxy";
        g_proxy->ready = PlaceProxy(v);
        if (g_proxy->ready)
        {
            g_proxy->poseStamp = GetTickCount64();
            LogOnce(ProxyCreated, "ready: local headgear + world weapon + actor.atb TP "
                    "layered graph (presentation-v7)");
        }
    }

    void DestroyProxyOnOwnerThread()
    {
        if (!g_proxy || g_proxy->nativeThread == GetCurrentThreadId()) DestroyProxy();
    }

    uintptr_t __fastcall Update(uintptr_t animation, uintptr_t rawDelta)
    {
        const uintptr_t result = reinterpret_cast<UpdateFn>(VisualHookSupport::Native(
            g_update))(animation, static_cast<int32_t>(rawDelta));
        const DWORD nativeError = GetLastError();
        bool locked = false;
        __try
        {
            __try
            {
                if (!InterlockedCompareExchange(&g_requested, 0, 0))
                {
                    // Uninstall requests are serviced in an engine callback on the thread
                    // that created the native objects, never on the feature/UI worker.
                    if (!TryAcquireSRWLockExclusive(&g_proxyLock))
                        __leave;
                    locked = true;
                    if (!InterlockedCompareExchange(&g_restoreFault, 0, 0)) DestroyProxyOnOwnerThread();
                    __leave;
                }
                LocalView v = {};
                // Other players, previews, weapons and the proxy itself do not drive this
                // path.
                if (!ResolveLocal(v))
                {
                    LogOnce(MissingComponent, "pending: local player absent; waiting for a "
                            "live match (proxy-init-v7)");
                    __leave;
                }
                if (animation != v.animation || Ptr(animation + 8) != v.actor)
                    __leave;
                if (!TryAcquireSRWLockExclusive(&g_proxyLock))
                    __leave;
                locked = true;
                LocalView current = {};
                const int delta = static_cast<int32_t>(rawDelta);
                bool firstPerson = false;
                float hp = 0.0f;
                const uintptr_t health = Ptr(v.actor + 0x1A8);
                if (delta >= 0 && delta <= 1000 &&
                    ReadNativeFirstPerson(v, firstPerson) && firstPerson && health &&
                    Memory::SafeReadFloat(health + 0x28, hp) && IsFinite(hp) && hp > 34.0f)
                    UpdateProxy(v, delta);
                else if (delta >= 0 && delta <= 1000 && IsLocalPlayerCamera(v.camera, current))
                    UpdateProxy(current, delta);
                else
                    DestroyProxyOnOwnerThread();
            } __except (ProxyException(GetExceptionInformation()))
            {
                // Native partial destruction is not retried after a fault. Keep its
                // storage and this DLL alive rather than repeat a possibly completed
                // release.
                Fault(ProxyFault, "proxy update/cleanup fault; feature disabled and "
                      "ownership retained");
            }
        } __finally
        {
            if (locked)
                ReleaseSRWLockExclusive(&g_proxyLock);
            SetLastError(nativeError);
        }
        return result;
    }

    struct RenderViewScope
    {
        uintptr_t node;
        float forward[3], eye[3];
    };

    bool TranslateBuiltView(RenderViewScope &s)
    {
        // Consume a freshly built native view, never a previously shifted view.
        // Only render outputs change. Local/world transforms, target, controller,
        // actor pose and dirty/identity flags remain native throughout collection.
        float view[16] = {}, eye[3] = {}, delta[3] = {};
        if (!ReadVector(s.node + 0x284, view, 16) ||
            !ReadVector(s.node + 0x1C0, eye))
            return false;
        for (unsigned row = 0; row < 3; ++row)
        {
            float length2 = 0.0f;
            for (unsigned axis = 0; axis < 3; ++axis)
                length2 += view[axis * 4 + row] * view[axis * 4 + row];
            if (!IsFinite(length2) || Abs(length2 - 1.0f) > 0.01f)
                return false;
            for (unsigned other = 0; other < row; ++other)
            {
                float dot = 0.0f;
                for (unsigned axis = 0; axis < 3; ++axis)
                    dot += view[axis * 4 + row] * view[axis * 4 + other];
                if (Abs(dot) > 0.01f) return false;
            }
        }
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            s.forward[axis] = -view[axis * 4 + 2];
            delta[axis] = -s.forward[axis] * kDistance + (axis == 2 ? kLift : 0.0f);
            s.eye[axis] = eye[axis] + delta[axis];
            if (!IsFinite(s.eye[axis])) return false;
        }
        for (unsigned row = 0; row < 3; ++row)
        {
            for (unsigned axis = 0; axis < 3; ++axis)
                view[12 + row] -= view[axis * 4 + row] * delta[axis];
            if (!IsFinite(view[12 + row])) return false;
        }
        for (unsigned i = 0; i < 16; ++i)
            *reinterpret_cast<float *>(s.node + 0x284 + i * 4) = view[i];
        WriteVector(s.node + 0x1C0, s.eye);
        // Rebuild every dependent render output, not VP alone: inverse view,
        // six normalized clipping planes, and frustum bounds used by culling.
        g_api.frustumUpdate(s.node + 0x1C0, 1);
        const unsigned char infiniteFar =
                static_cast<unsigned char>(Slot<NodeFn>(s.node, 0x2C8)(s.node));
        g_api.frustumPlanes(s.node + 0x1C0, s.node + 0x304, infiniteFar);
        return true;
    }


    struct HiddenMesh
    {
        uintptr_t node;
        bool changed;
    };

    struct RepresentationScope
    {
        RenderViewScope camera;
        HiddenMesh meshes[1024];
        SIZE_T meshCount;
        float projection[16];
        bool locked, attached, viewBuilt, projectionReady, firstPerson;
        LocalView nativeView;
    };

    bool CapturePassProjection(RepresentationScope &s)
    {
        float view[16] = {};
        if (!ReadVector(s.camera.node + 0x284, view, 16)) return false;
        // A translated camera must retain its intended forward direction. Do
        // not publish a flipped/recomputed foreign view as the ESP projection.
        const float alignment = -view[2] * s.camera.forward[0] -
                                view[6] * s.camera.forward[1] -
                                view[10] * s.camera.forward[2];
        if (!IsFinite(alignment) || alignment <= 0.999f)
        {
            LogOnce(ProjectionMismatch,
                    "projection pending: native view differs from TP direction; suppress ESP snapshot");
            return false;
        }
        return ReadVector(s.camera.node + 0x304, s.projection, 16);
    }

    void *volatile g_viewScope = nullptr;
    volatile LONG g_viewThread = 0;

    bool SnapshotFirstPersonMeshes(uintptr_t root, RepresentationScope &s)
    {
        uintptr_t node = root;
        for (unsigned visited = 0; node && visited < 4096; ++visited)
        {
            const uint32_t type =
                    static_cast<uint32_t>(Slot<NodeFn>(node, 0x1A8)(node));
            // Mesh/skin/mesh-LOD only. 'daen'/'daeb' are transform containers: never
            // hide those or the FP skeleton/camera beneath them would stop being
            // visible.
            if (type == 0x6D656164 || type == 0x73656164 || type == 0x4D656164)
            {
                uint32_t flags = 0;
                if (!Memory::SafeReadInt(node + 0x160, flags) || s.meshCount == 1024)
                    return false;
                if (flags & 8)
                {
                    GrabNode(node);
                    s.meshes[s.meshCount].node = node;
                    s.meshes[s.meshCount].changed = false;
                    ++s.meshCount;
                }
            }
            if (!NextNode(root, node, node))
                return false;
        }
        return node == 0 && s.meshCount != 0;
    }

    void EndRepresentation(RepresentationScope &s)
    {
        if (s.viewBuilt)
        {
            s.viewBuilt = false;
            Slot<NodeFn>(s.camera.node, 0x2E8)(
                s.camera.node); // Restore FP view/frustum AFTER draw consumption.
        }
        for (SIZE_T i = s.meshCount; i > 0; --i)
        {
            HiddenMesh &m = s.meshes[i - 1];
            if (m.changed)
            {
                uint32_t flags = 0;
                if (Memory::SafeReadInt(m.node + 0x160, flags) && !(flags & 8))
                    Visible(m.node, true);
                m.changed = false;
            }
            const uintptr_t retained = m.node;
            m.node = 0;
            s.meshCount = i - 1;
            DropNode(retained);
        }
        if (s.attached && g_proxy)
        {
            InterlockedExchange64(&g_attachedProxyRoot, 0);
            Visible(g_proxy->root, false);
            Detach(g_proxy->root);
            Scene(g_proxy->root, 0);
            s.attached = false;
        }
        InterlockedExchange64(&g_attachedProxyRoot, 0);
    }

    bool BeginRepresentation(uintptr_t scene, uintptr_t rootReference,
                             RepresentationScope &s)
    {
        if (!TryAcquireSRWLockExclusive(&g_proxyLock))
            return false;
        s.locked = true;
        LocalView v = {};
        if (!ResolveLocal(v) || scene != v.scene)
            return false;
        InvalidateVisualFrame(); // A failed main-pass setup must not reuse a prior
        // pose.
        bool firstPerson = false;
        if (!ReadNativeFirstPerson(v, firstPerson)) return false;
        if (firstPerson)
        {
            s.firstPerson = true;
            s.nativeView = v;
            return true; // Native pass: no TP attachment, FP hiding or view translation.
        }
        if (!IsLocalPlayerCamera(v.camera, v)) return false;
        // The native collector dereferences RDX as an optional root reference. Use
        // its actual root (GlobalRoot or Scene Manager Root), never an unrelated
        // subtree.
        const uintptr_t sceneRoot = Ptr(scene + 0x10);
        uintptr_t requestedRoot = 0;
        if (!sceneRoot || !rootReference ||
            !Memory::SafeReadPtr(rootReference, requestedRoot))
            return false;
        const uintptr_t collectionRoot = requestedRoot ? requestedRoot : sceneRoot;
        if (collectionRoot == v.root || Ptr(collectionRoot + 0x148) != v.scene)
            return false;
        const uintptr_t node = v.camera;
        if (!g_proxy || !g_proxy->ready || g_proxy->actor != v.actor ||
            g_proxy->world != v.world || g_proxy->sourceRoot != v.root ||
            GetTickCount64() - g_proxy->poseStamp > 250)
            return Skip(ProxyPending, "pending: waiting for a valid independent TP "
                        "pose; retaining first-person view");
        if (!SnapshotFirstPersonMeshes(v.root, s) || !PlaceProxy(v))
            return false;
        uintptr_t parent = v.root;
        for (unsigned i = 0; parent != collectionRoot && i < 96; ++i)
        {
            const uintptr_t above = Ptr(parent + 0x118);
            if (!above || above == parent || i == 95)
                return false;
            parent = above;
        }
        if (parent != collectionRoot)
            return false;
        uintptr_t root = g_proxy->root;
        s.attached = true; // Also unwind a partially completed native attach.
        Slot<NodeRefFn>(parent, 0xC8)(parent, &root);
        if (Ptr(root + 0x118) != parent)
            return false;
        Scene(root, v.scene);
        Visible(root, true);
        InterlockedExchange64(&g_attachedProxyRoot, static_cast<LONG64>(root));
        if (Ptr(Ptr(node) + 0x2E8) != g_api.viewBuildEntry)
            return Skip(UnsupportedEye, "skip: unsupported native view builder");
        s.camera.node = node;
        s.viewBuilt = true;
        Slot<NodeFn>(node, 0x2E8)(
            node); // Build fresh native outputs before the first TP render offset.
        if (!TranslateBuiltView(s.camera)) return false;
        // IDA CameraSceneNode_BuildViewAndFrustum / Frustum_UpdateMatrices:
        // camera.frustum(+0x1C0).viewProjection(+0x144) = camera+0x304.
        // Never use SceneRoot+0x190: that is the current render-pass frustum scratch.
        s.projectionReady = CapturePassProjection(s);
        const TreeUpdate spatial = {0.0f, 1, {0, 0, 0}};
        g_api.updateTree(
            &spatial,
            root); // Native LOD, world transforms and skin render preparation.
        for (SIZE_T i = 0; i < s.meshCount; ++i)
        {
            s.meshes[i].changed = true;
            Visible(s.meshes[i].node, false);
        }
        LogOnce(Applied, "pass prepared: TP attached and FP geometry hidden BEFORE "
                "native culling; not a GPU success claim");
        return true;
    }

    // Hook the VIEW BUILDER, not camera queue insertion. Each native rebuild
    // resets outputs from untouched FP inputs; apply the TP offset exactly once
    // afterwards, before queue insertion/culling can consume those outputs.
    uintptr_t __fastcall Render(uintptr_t node)
    {
        const uintptr_t result = reinterpret_cast<BuildViewFn>(
            VisualHookSupport::Native(g_render))(node);
        const DWORD nativeError = GetLastError();
        __try
        {
            if (static_cast<DWORD>(InterlockedCompareExchange(&g_viewThread, 0, 0)) ==
                GetCurrentThreadId())
            {
                auto *scope = static_cast<RepresentationScope *>(
                    InterlockedCompareExchangePointer(&g_viewScope, nullptr, nullptr));
                if (scope && scope->attached && scope->camera.node == node)
                {
                    scope->projectionReady = false;
                    if (!TranslateBuiltView(scope->camera))
                        Fault(InvalidGeometry, "native render-view translation failed");
                    else
                        scope->projectionReady = CapturePassProjection(*scope);
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER)
        {
            InvalidateVisualFrame();
            Fault(AccessFault, "render-view output update fault; native inputs retained");
        }
        SetLastError(nativeError);
        return result;
    }

    uintptr_t RenderPass(uintptr_t scene, uintptr_t rootReference,
                         uintptr_t rawMode, uintptr_t native)
    {
        RepresentationScope s = {};
        const DWORD callerError = GetLastError();
        uintptr_t result = 0;
        bool published = false;
        __try
        {
            __try
            {
                if (!static_cast<unsigned char>(rawMode) &&
                    InterlockedCompareExchange(&g_requested, 0, 0))
                {
                    LogOnce(HookEntered, "scene-pass callback entered BEFORE collection");
                    if (BeginRepresentation(scene, rootReference, s))
                    {
                        InterlockedExchange(&g_viewThread,
                                            static_cast<LONG>(GetCurrentThreadId()));
                        InterlockedExchangePointer(&g_viewScope, &s);
                        published = true;
                    } else
                        EndRepresentation(s);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
                __try
                {
                    EndRepresentation(s);
                } __except (EXCEPTION_EXECUTE_HANDLER)
                {
                    Fault(RestoreFault, "scene-pass setup restoration fault");
                }
                Fault(AccessFault, "scene-pass setup fault; native pass retained");
            }
            SetLastError(callerError);
            // Keep TP attached / FP hidden through collection, bucket insertion AND
            // drawing.
            result = reinterpret_cast<PassFn>(native)(
                scene, rootReference, static_cast<unsigned char>(rawMode));
            const DWORD passError = GetLastError();
            if (published)
            {
                PublishVisualFrame(s.projection, s.projectionReady,
                                   s.firstPerson ? &s.nativeView : nullptr);
                LogOnce(PassCompleted, "native scene pass returned; visibility "
                        "restoration follows queue consumption");
            }
            SetLastError(passError);
        } __finally
        {
            const DWORD nativeError = GetLastError();
            if (published)
            {
                InterlockedExchangePointer(&g_viewScope, nullptr);
                InterlockedExchange(&g_viewThread, 0);
            }
            __try
            {
                EndRepresentation(s);
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
                Fault(RestoreFault,
                      "scene-pass final restoration fault; feature disabled");
            }
            if (s.locked)
                ReleaseSRWLockExclusive(&g_proxyLock);
            SetLastError(nativeError);
        }
        return result;
    }

    bool PrepareNative()
    {
        const uintptr_t passSite =
                Memory::FindUniquePattern(GAME_MODULE, kPassPattern, kPassMask);
        const uintptr_t pass = passSite ? VisualHookSupport::Entry(passSite) : 0;
        const uintptr_t update =
                Memory::FindUniquePattern(GAME_MODULE, kUpdatePattern, kUpdateMask);
        const uintptr_t construct =
                Memory::FindUniquePattern(GAME_MODULE, kConstructPattern, kConstructMask);
        const uintptr_t factory = Memory::FindUniquePattern(
            GAME_MODULE, kComponentFactoryPattern, kComponentFactoryMask);
        const uintptr_t add = Memory::FindUniquePattern(
            GAME_MODULE, kAddComponentPattern, kAddComponentMask);
        const uintptr_t load =
                Memory::FindUniquePattern(GAME_MODULE, kLoadScenePattern, kLoadSceneMask);
        const uintptr_t appearance = Memory::FindUniquePattern(
            GAME_MODULE, kAppearancePattern, kAppearanceMask);
        const uintptr_t profile =
                Memory::FindUniquePattern(GAME_MODULE, kProfilePattern, kProfileMask);
        const uintptr_t start =
                Memory::FindUniquePattern(GAME_MODULE, kStartClipPattern, kStartClipMask);
        const uintptr_t definitions = Memory::FindUniquePattern(
            GAME_MODULE, kDefinitionsPattern, kDefinitionsMask);
        const uintptr_t tree = Memory::FindUniquePattern(
            GAME_MODULE, kUpdateTreePattern, kUpdateTreeMask);
        const uintptr_t stateRequest = Memory::FindUniquePattern(
            GAME_MODULE, kStateRequestPattern, kStateRequestMask);
        const uintptr_t blendInput = Memory::FindUniquePattern(
            GAME_MODULE, kBlendInputPattern, kBlendInputMask);
        const uintptr_t blendPair =
                Memory::FindUniquePattern(GAME_MODULE, kBlendPairPattern, kBlendPairMask);
        const uintptr_t advancePairs = Memory::FindUniquePattern(
            GAME_MODULE, kAdvancePairsPattern, kAdvancePairsMask);
        const uintptr_t prepareBlendSpace = Memory::FindUniquePattern(
            GAME_MODULE, kPrepareBlendSpacePattern, kPrepareBlendSpaceMask);
        const uintptr_t viewBuild = Memory::FindUniquePattern(
            GAME_MODULE, kViewBuildPattern, kViewBuildMask);
        const uintptr_t frustumUpdate = Memory::FindUniquePattern(
            GAME_MODULE, kFrustumUpdatePattern, kFrustumUpdateMask);
        const uintptr_t frustumPlanes = Memory::FindUniquePattern(
            GAME_MODULE, kFrustumPlanesPattern, kFrustumPlanesMask);
        if (!viewBuild || !frustumUpdate || !frustumPlanes ||
            !pass || !update || !construct || !factory || !add || !load ||
            !appearance || !profile || !start || !definitions || !tree ||
            !stateRequest || !blendInput || !blendPair || !advancePairs || !prepareBlendSpace)
        {
            SetLastError(ERROR_NOT_FOUND);
            return false;
        }
        uint32_t kind = 0, relative = 0;
        uint8_t owner = 0, mapOffset = 0, actorFlag = 0, actorState = 0;
        if (!Memory::SafeReadInt(factory + 31, kind) || kind != 0x6E6D3554 ||
            !Memory::SafeReadByte(update + 38, owner) || owner != 8 ||
            !Memory::SafeReadByte(definitions + 10, mapOffset) || mapOffset != 0x18 ||
            !Memory::SafeReadByte(profile + 2, actorFlag) || actorFlag != 0x50 ||
            !Memory::SafeReadByte(profile + 8, actorState) || actorState != 0x54 ||
            !Memory::SafeReadInt(definitions + 3, relative))
        {
            SetLastError(ERROR_REVISION_MISMATCH);
            return false;
        }
        g_api.viewBuildEntry = viewBuild;
        g_api.frustumUpdate = reinterpret_cast<FrustumUpdateFn>(frustumUpdate);
        g_api.frustumPlanes = reinterpret_cast<FrustumPlanesFn>(frustumPlanes);
        g_api.stateRequest = reinterpret_cast<StateRequestFn>(stateRequest);
        g_api.blendInput = reinterpret_cast<BlendInputFn>(blendInput);
        g_api.blendPair = reinterpret_cast<BlendPairFn>(blendPair);
        g_api.advancePairs = reinterpret_cast<AdvancePairsFn>(advancePairs);
        g_api.prepareBlendSpace = reinterpret_cast<PrepareBlendSpaceFn>(prepareBlendSpace);
        g_api.construct = reinterpret_cast<ConstructFn>(construct);
        g_api.componentFactory = reinterpret_cast<ComponentFactoryFn>(factory);
        g_api.addComponent = reinterpret_cast<AddComponentFn>(add);
        g_api.loadScene = reinterpret_cast<LoadSceneFn>(load);
        g_api.appearance = reinterpret_cast<AppearanceFn>(appearance);
        g_api.profile = reinterpret_cast<ProfileFn>(profile);
        g_api.startClip = reinterpret_cast<StartClipFn>(start);
        g_api.updateTree = reinterpret_cast<UpdateTreeFn>(tree);
        g_api.definitionsSlot = definitions + 7 + static_cast<int32_t>(relative);
        g_api.updateEntry = update;
        BYTE expected[5] = {};
        if (Memory::ReadMemoryBlock(update, expected, sizeof(expected)) !=
            sizeof(expected))
            return false;
        if (!VisualHookSupport::Prepare(g_update, update, expected, sizeof(expected),
                                        reinterpret_cast<void *>(&Update)))
            return false;
        g_passEntry = pass;
        return true; // ThermalVision's frame bridge owns this entry; acquire its
        // shared lease at enable.
    }
} // namespace

UINT_PTR ThirdPerson::AttachedProxyRoot()
{
    return static_cast<UINT_PTR>(InterlockedCompareExchange64(&g_attachedProxyRoot, 0, 0));
}

bool ThirdPerson::TryInstall()
{
    AcquireSRWLockExclusive(&g_lifecycle);
    bool ok = !InterlockedCompareExchange(&g_restoreFault, 0, 0);
    if (!ok)
        SetLastError(ERROR_INVALID_DATA);
    if (ok && !g_prepared)
    {
        g_localSlot = Memory::ResolveAddress(LOCAL_PLAYER_BASE);
        if (!g_entry)
            g_entry = Memory::FindUniquePattern(GAME_MODULE, kPattern, kMask);
        ok = g_localSlot && g_entry;
        if (!ok)
            SetLastError(ERROR_NOT_FOUND);
        if (ok)
        {
            BYTE expected[kEntrySize] = {};
            uint32_t builder = 0, owner = 0, active = 0;
            ok = Memory::ReadMemoryBlock(g_entry, expected, sizeof(expected)) ==
                 sizeof(expected) &&
                 Memory::SafeReadInt(g_entry + 21, builder) && builder == 0x2E8 &&
                 Memory::SafeReadInt(g_entry + 28, owner) && owner == 0x148 &&
                 Memory::SafeReadInt(g_entry + 35, active) && active == 0x228;
            if (!ok)
                SetLastError(ERROR_REVISION_MISMATCH);
            if (ok)
                ok = PrepareNative();
            // IDA whole instructions: mov rax,rsp (3) + mov [rax+10h],rbx (4).
            BYTE viewExpected[7] = {};
            if (ok)
                ok = Memory::ReadMemoryBlock(g_api.viewBuildEntry, viewExpected,
                                             sizeof(viewExpected)) == sizeof(viewExpected);
            if (ok)
                ok = VisualHookSupport::Prepare(g_render, g_api.viewBuildEntry,
                                                viewExpected, sizeof(viewExpected),
                                                reinterpret_cast<void *>(&Render));
            g_prepared = ok;
        }
    }
    if (ok)
    {
        if (!isEnabled)
            InterlockedExchange(&g_diagnosticsSeen, 0);
        // ThermalVision and TP must not create two MinHook hooks on the same entry.
        ok = VisualHookSupport::Enable(g_update) &&
             VisualHookSupport::Enable(g_render) &&
             VisualHookSupport::AcquireScenePass(g_passEntry);
        if (ok)
        {
            if (!isEnabled)
                InvalidateVisualFrame();
            InterlockedExchange(&g_requested, 1);
        }
    }
    if (!ok)
    {
        const DWORD error = GetLastError();
        InterlockedExchange(&g_requested, 0);
        VisualHookSupport::ReleaseScenePass();
        VisualHookSupport::Disable(g_render);
        bool pending = true;
        if (TryAcquireSRWLockExclusive(&g_proxyLock))
        {
            pending = g_proxy != nullptr;
            ReleaseSRWLockExclusive(&g_proxyLock);
        }
        if (!pending)
            VisualHookSupport::Disable(g_update);
        SetLastError(error);
    }
    isEnabled = ok;
    const DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    if (ok)
        LogOnce(Installed, "installed: TP init-v7; scene-pass + camera + animation; waiting for local proxy");
    else if (LogOnce(InstallFailed,
                     "installation failed; desired state will retry"))
        DllLogger::LogAddr("THIRDPERSON", "Win32 error=", error, "");
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(error);
    return ok;
}

bool ThirdPerson::TryUninstall()
{
    InterlockedExchange64(&g_attachedProxyRoot, 0);
    InvalidateVisualFrame();
    AcquireSRWLockExclusive(&g_lifecycle);
    InterlockedExchange(&g_requested, 0);
    // Stop/drain the outer pass FIRST. Its in-flight camera callback must remain
    // available until the pass has restored the original view and mesh
    // visibility.
    const bool passStopped = VisualHookSupport::ReleaseScenePass();
    const DWORD passError = passStopped ? ERROR_SUCCESS : GetLastError();
    const bool renderStopped =
            passStopped ? VisualHookSupport::Disable(g_render) : false;
    const DWORD renderError = renderStopped
                                  ? ERROR_SUCCESS
                                  : passStopped
                                        ? GetLastError()
                                        : passError;
    bool pending = true;
    if (TryAcquireSRWLockExclusive(&g_proxyLock))
    {
        pending = g_proxy != nullptr;
        ReleaseSRWLockExclusive(&g_proxyLock);
    }
    const bool fault = InterlockedCompareExchange(&g_restoreFault, 0, 0) != 0;
    // Leave the update bridge enabled until its creating thread frees the owned
    // native object. The existing feature worker retries ERROR_RETRY, retaining
    // DLL.
    const bool updateStopped =
            pending && !fault ? false : VisualHookSupport::Disable(g_update);
    const DWORD updateError = pending && !fault
                                  ? ERROR_RETRY
                                  : updateStopped
                                        ? ERROR_SUCCESS
                                        : GetLastError();
    const bool ok = passStopped && renderStopped && updateStopped && !fault;
    isEnabled = false;
    const DWORD error = fault
                            ? ERROR_INVALID_DATA
                            : !renderStopped
                                  ? renderError
                                  : updateError;
    ReleaseSRWLockExclusive(&g_lifecycle);
    SetLastError(ok ? ERROR_SUCCESS : error);
    return ok;
}

void ThirdPerson::Install()
{
    TryInstall();
}

void ThirdPerson::Uninstall()
{
    TryUninstall();
}

// Called by the existing shared scene-pass bridge in ThermalVision.cpp. The
// native function pointer is supplied by that sole owner, never re-hooked or
// called twice.
namespace ThirdPerson
{
    uintptr_t RenderScenePass(uintptr_t scene, uintptr_t rootReference,
                              unsigned char mode, uintptr_t native)
    {
        if (!InterlockedCompareExchange(&g_requested, 0, 0))
            return reinterpret_cast<PassFn>(native)(scene, rootReference, mode);
        return RenderPass(scene, rootReference, mode, native);
    }
} // namespace ThirdPerson

ThirdPerson::VisualSkeletonStatus
ThirdPerson::CopyVisualSkeleton(UINT_PTR actor, SkeletonSnapshot *outSkeleton,
                                float *outMatrix)
{
    if (outSkeleton)
        *outSkeleton = {};
    if (!InterlockedCompareExchange(&g_requested, 0, 0))
        return VisualSkeletonStatus::Inactive;
    if (!actor || !outSkeleton || !outMatrix)
        return VisualSkeletonStatus::Pending;
    LocalView local = {};
    if (!ResolveLocal(local) || local.actor != actor)
        return VisualSkeletonStatus::Pending;
    AcquireSRWLockShared(&g_visualFrameLock);
    const bool valid = g_visualFrame.ready && g_visualFrame.actor == actor &&
                       g_visualFrame.sourceRoot == local.root &&
                       g_visualFrame.world == local.world &&
                       GetTickCount64() - g_visualFrame.stamp <= 250 &&
                       InterlockedCompareExchange(&g_requested, 0, 0) != 0;
    const bool firstPerson = valid && g_visualFrame.firstPerson;
    if (valid && !firstPerson)
    {
        *outSkeleton = g_visualFrame.skeleton;
        for (unsigned i = 0; i < 16; ++i)
            outMatrix[i] = g_visualFrame.matrix[i];
    }
    ReleaseSRWLockShared(&g_visualFrameLock);
    // Use the COMPLETED pass mode, not a freshly sampled aim key. This avoids
    // pairing a previous TP frame with a newly changed FP flag (or vice versa).
    if (firstPerson) return VisualSkeletonStatus::Inactive;
    if (!valid || !IsLocalPlayerCamera(local.camera, local))
        return VisualSkeletonStatus::Pending;
    return VisualSkeletonStatus::Ready;
}
