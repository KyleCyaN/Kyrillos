#include "Revive.h"
#include "features/common/MultiplayerMatch.h"
#include "features/common/RetainedDetour.h"
#include "RespawnFade.h"
#include "features.h"
#include "memory.h"
#include "menu.h"
#include "shared.h"
#include "../../../../Shared/ConfigValidation.h"
#include "../../../../Shared/ReviveMovementHold.h"
#include "utils/DllLogger.h"
#include <Windows.h>

namespace Revive
{
    bool repeat = true;
    int intervalMs = 1000;
    ReviveConditions::Config conditions = {};

    namespace
    {
        // Request RVA 0x842490; frame-end flush RVA 0x3261C0.
        static constexpr BYTE kRequestPattern[] = {
            0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp+arg_0], rbx
            0x48, 0x89, 0x6C, 0x24, 0x00, // mov [rsp+arg_8], rbp
            0x48, 0x89, 0x74, 0x24, 0x00, // mov [rsp+arg_10], rsi
            0x48, 0x89, 0x7C, 0x24, 0x00, // mov [rsp+arg_18], rdi
            0x41, 0x56, // push r14
            0x48, 0x83, 0xEC, 0x00, // sub rsp, 50h
            0x48, 0x8B, 0xF9, // mov rdi, rcx
            0x33, 0xDB, // xor ebx, ebx
            0x48, 0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, // mov rcx, cs:qword_7FF611C48268
            0x41, 0x8B, 0xF1, // mov esi, r9d
            0x41, 0x8B, 0xE8, // mov ebp, r8d
            0x44, 0x8B, 0xF2, // mov r14d, edx
            0x48, 0x85, 0xC9, // test rcx, rcx
            0x75, 0x00, // jnz short loc_7FF6107924C9
            0x44, 0x8B, 0xD3, // mov r10d, ebx
            0xEB, 0x00, // jmp short loc_7FF6107924D6
            0x48, 0x8B, 0x01, // mov rax, [rcx]
            0xFF, 0x50, 0x00, // call qword ptr [rax+10h]
            0x4C, 0x8B, 0x15, 0x00, 0x00, 0x00, 0x00, // mov r10, cs:qword_7FF611C48268
            0x48, 0x63, 0x8F, 0x00, 0x00, 0x00, 0x00, // movsxd rcx, dword ptr [rdi+15C8h]
            0x83, 0xF9, 0x00, // cmp ecx, 0FFFFFFFFh
        };
        static constexpr char kRequestMask[] =
                "****?" // mov [rsp+arg_0], rbx
                "****?" // mov [rsp+arg_8], rbp
                "****?" // mov [rsp+arg_10], rsi
                "****?" // mov [rsp+arg_18], rdi
                "**" // push r14
                "***?" // sub rsp, 50h
                "***" // mov rdi, rcx
                "**" // xor ebx, ebx
                "***????" // mov rcx, cs:qword_7FF611C48268
                "***" // mov esi, r9d
                "***" // mov ebp, r8d
                "***" // mov r14d, edx
                "***" // test rcx, rcx
                "*?" // jnz short loc_7FF6107924C9
                "***" // mov r10d, ebx
                "*?" // jmp short loc_7FF6107924D6
                "***" // mov rax, [rcx]
                "**?" // call qword ptr [rax+10h]
                "***????" // mov r10, cs:qword_7FF611C48268
                "***????" // movsxd rcx, dword ptr [rdi+15C8h]
                "**?"; // cmp ecx, 0FFFFFFFFh
        static_assert(sizeof(kRequestPattern) == sizeof(kRequestMask) - 1, "AOB/mask length mismatch");
        static_assert(sizeof(kRequestPattern) == sizeof(kRequestMask) - 1, "AOB length mismatch");

        // Frame-end writer finalization and queueing (RVA 0x3261C0).
        static constexpr BYTE kFlushPattern[] = {
            0x40, 0x53, // push rbx
            0x48, 0x83, 0xEC, 0x00, // sub rsp, 40h
            0x48, 0x8B, 0x41, 0x00, // mov rax, [rcx+10h]
            0x48, 0x8B, 0xD9, // mov rbx, rcx
            0x48, 0x85, 0xC0, // test rax, rax
            0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz loc_7FF610276369
            0x80, 0xB8, 0x00, 0x00, 0x00, 0x00, 0x00, // cmp byte ptr [rax+204h], 0
            0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz loc_7FF610276369
            0x33, 0xC0, // xor eax, eax
        };
        static constexpr char kFlushMask[] =
                "**" // push rbx
                "***?" // sub rsp, 40h
                "***?" // mov rax, [rcx+10h]
                "***" // mov rbx, rcx
                "***" // test rax, rax
                "**????" // jz loc_7FF610276369
                "**?????" // cmp byte ptr [rax+204h], 0
                "**????" // jz loc_7FF610276369
                "**"; // xor eax, eax
        static_assert(sizeof(kFlushPattern) == sizeof(kFlushMask) - 1, "AOB/mask length mismatch");
        static_assert(sizeof(kFlushPattern) == sizeof(kFlushMask) - 1, "AOB length mismatch");

        // Local respawn callback: profile+0x590 / +0x58C supply the two selection bytes.
        static constexpr BYTE kProfilePattern[] = {
            0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:qword_7FF611C47D68
            0xC6, 0x83, 0x00, 0x00, 0x00, 0x00, 0x00, // mov byte ptr [rbx+7F8h], 1
            0x8B, 0x91, 0x00, 0x00, 0x00, 0x00, // mov edx, [rcx+15C8h]; playerId
            0x44, 0x8B, 0x88, 0x00, 0x00, 0x00, 0x00, // mov r9d, [rax+58Ch]; selection2
            0x44, 0x8B, 0x80, 0x00, 0x00, 0x00, 0x00, // mov r8d, [rax+590h]; selection1
            0xE8, 0x00, 0x00, 0x00, 0x00, // call Multiplayer_QueueRequestRespawnWithPosition
            0x48, 0x83, 0xC4, 0x00, // add rsp, 30h
            0x5B, // pop rbx
            0xC3, // retn
        };
        static constexpr char kProfileMask[] =
                "***????" // mov rax, cs:qword_7FF611C47D68
                "**?????" // mov byte ptr [rbx+7F8h], 1
                "**????" // mov edx, [rcx+15C8h]; playerId
                "***????" // mov r9d, [rax+58Ch]; selection2
                "***????" // mov r8d, [rax+590h]; selection1
                "*????" // call Multiplayer_QueueRequestRespawnWithPosition
                "***?" // add rsp, 30h
                "*" // pop rbx
                "*"; // retn
        static_assert(sizeof(kProfilePattern) == sizeof(kProfileMask) - 1, "AOB/mask length mismatch");
        static_assert(sizeof(kProfilePattern) == sizeof(kProfileMask) - 1, "AOB length mismatch");

        // Authority consumes the same request through its normal handler (RVA 0x8425C0).
        static constexpr BYTE kHostPattern[] = {
            0x40, 0x57, // push rdi
            0x41, 0x56, // push r14
            0x48, 0x81, 0xEC, 0x00, 0x00, 0x00, 0x00, // sub rsp, 88h
            0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:__security_cookie
            0x48, 0x33, 0xC4, // xor rax, rsp
            0x48, 0x89, 0x44, 0x24, 0x00, // mov [rsp+98h+var_30], rax
            0x48, 0x8B, 0xF9, // mov rdi, rcx
            0x4C, 0x8B, 0xF2, // mov r14, rdx
            0x0F, 0xB6, 0x89, 0x00, 0x00, 0x00, 0x00, // movzx ecx, byte ptr [rcx+0BCh]
            0x84, 0xC9, // test cl, cl
            0x74, 0x00, // jz short loc_7FF6107925F8
            0x83, 0xBF, 0x00, 0x00, 0x00, 0x00, 0x00, // cmp dword ptr [rdi+1870h], 0Bh
            0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz loc_7FF6107929A0
            0x8B, 0x87, 0x00, 0x00, 0x00, 0x00, // mov eax, [rdi+1870h]
            0x83, 0xF8, 0x00, // cmp eax, 8
            0x0F, 0x84, 0x00, 0x00, 0x00, 0x00, // jz loc_7FF6107929A0
        };
        static constexpr char kHostMask[] =
                "**" // push rdi
                "**" // push r14
                "***????" // sub rsp, 88h
                "***????" // mov rax, cs:__security_cookie
                "***" // xor rax, rsp
                "****?" // mov [rsp+98h+var_30], rax
                "***" // mov rdi, rcx
                "***" // mov r14, rdx
                "***????" // movzx ecx, byte ptr [rcx+0BCh]
                "**" // test cl, cl
                "*?" // jz short loc_7FF6107925F8
                "**?????" // cmp dword ptr [rdi+1870h], 0Bh
                "**????" // jz loc_7FF6107929A0
                "**????" // mov eax, [rdi+1870h]
                "**?" // cmp eax, 8
                "**????"; // jz loc_7FF6107929A0
        static_assert(sizeof(kHostPattern) == sizeof(kHostMask) - 1, "AOB/mask length mismatch");
        static_assert(sizeof(kHostPattern) == sizeof(kHostMask) - 1, "AOB length mismatch");

        using RequestFn = __int64(__fastcall *)(uintptr_t, unsigned short,
                                                unsigned char, unsigned char);
        // ID109 serializer accepts explicit coordinates and a scene identifier.
        static constexpr BYTE kSerializePattern[] = {
            0x48, 0x89, 0x5C, 0x24, 0x00, // mov [rsp+arg_10], rbx
            0x55, // push rbp
            0x56, // push rsi
            0x57, // push rdi
            0x48, 0x83, 0xEC, 0x00, // sub rsp, 50h
            0x48, 0x8B, 0x05, 0x00, 0x00, 0x00, 0x00, // mov rax, cs:__security_cookie
            0x48, 0x33, 0xC4, // xor rax, rsp
            0x48, 0x89, 0x44, 0x24, 0x00, // mov [rsp+68h+var_28], rax
            0x41, 0x0F, 0xB6, 0xE9, // movzx ebp, r9b
            0x41, 0x0F, 0xB7, 0xF0, // movzx esi, r8w
            0x48, 0x8B, 0xDA, // mov rbx, rdx
            0x48, 0x8B, 0xF9, // mov rdi, rcx
            0x0F, 0x57, 0xC0, // xorps xmm0, xmm0
            0x0F, 0x11, 0x44, 0x24, 0x00, // movups [rsp+68h+var_48], xmm0
            0x0F, 0x11, 0x44, 0x24, 0x00, // movups [rsp+68h+var_38], xmm0
            0x48, 0x89, 0x4C, 0x24, 0x00, // mov qword ptr [rsp+68h+var_38], rcx
            0x48, 0x89, 0x54, 0x24, 0x00, // mov qword ptr [rsp+68h+var_48+8], rdx
            0xC6, 0x44, 0x24, 0x00, 0x00, // mov byte ptr [rsp+68h+var_38+8], 0
            0x8B, 0x42, 0x00, // mov eax, [rdx+10h]
            0x89, 0x44, 0x24, 0x00, // mov dword ptr [rsp+68h+var_48], eax
            0x48, 0x8B, 0x01, // mov rax, [rcx]
            0xFF, 0x50, 0x00, // call qword ptr [rax+8]
            0x44, 0x8B, 0xC0, // mov r8d, eax
            0xB2, 0x6D, // mov dl, 6Dh ; 'm' ; message-kind discriminator (kept exact)
        };
        static constexpr char kSerializeMask[] =
                "****?" // mov [rsp+arg_10], rbx
                "*" // push rbp
                "*" // push rsi
                "*" // push rdi
                "***?" // sub rsp, 50h
                "***????" // mov rax, cs:__security_cookie
                "***" // xor rax, rsp
                "****?" // mov [rsp+68h+var_28], rax
                "****" // movzx ebp, r9b
                "****" // movzx esi, r8w
                "***" // mov rbx, rdx
                "***" // mov rdi, rcx
                "***" // xorps xmm0, xmm0
                "****?" // movups [rsp+68h+var_48], xmm0
                "****?" // movups [rsp+68h+var_38], xmm0
                "****?" // mov qword ptr [rsp+68h+var_38], rcx
                "****?" // mov qword ptr [rsp+68h+var_48+8], rdx
                "***??" // mov byte ptr [rsp+68h+var_38+8], 0
                "**?" // mov eax, [rdx+10h]
                "***?" // mov dword ptr [rsp+68h+var_48], eax
                "***" // mov rax, [rcx]
                "**?" // call qword ptr [rax+8]
                "***" // mov r8d, eax
                "**"; // mov dl, 6Dh ; 'm' ; message-kind discriminator (kept exact)
        static_assert(sizeof(kSerializePattern) == sizeof(kSerializeMask) - 1, "AOB/mask length mismatch");
        static_assert(sizeof(kSerializePattern) == sizeof(kSerializeMask) - 1, "AOB length mismatch");

        using SerializeFn = __int64(__fastcall *)(uintptr_t, uintptr_t, unsigned short,
                                                  unsigned char, unsigned char, const float *, unsigned int);
        // Actor_GetCurrentWorldPosition (RVA 0xE3520): uses the physics body when
        // actor+880 or actor+376 selects that branch; otherwise reads actor+88 XYZ.
        static constexpr BYTE kPositionPattern[] = {
            0x40, 0x53, // push rbx
            0x48, 0x83, 0xEC, 0x00, // sub rsp, 20h
            0x48, 0x83, 0xB9, 0x00, 0x00, 0x00, 0x00, 0x00, // cmp qword ptr [rcx+370h], 0
            0x48, 0x8B, 0xDA, // mov rbx, rdx
            0x74, 0x00, // jz short loc_7FF610033548
            0x48, 0x8B, 0x89, 0x00, 0x00, 0x00, 0x00, // mov rcx, [rcx+0B8h]
            0xE8, 0x00, 0x00, 0x00, 0x00,
            // call PhysicsBody_ReadCurrentWorldPosition; Physics-body current XYZ: flags+352 bit 0x800 selects AABB center from virtual slot+128; otherwise reads matrix translation from virtual slot+136. Output is caller float[3].
            0x48, 0x8B, 0xC3, // mov rax, rbx
            0x48, 0x83, 0xC4, 0x00, // add rsp, 20h
            0x5B, // pop rbx
            0xC3, // retn
        };
        static constexpr char kPositionMask[] =
                "**" // push rbx
                "***?" // sub rsp, 20h
                "***?????" // cmp qword ptr [rcx+370h], 0
                "***" // mov rbx, rdx
                "*?" // jz short loc_7FF610033548
                "***????" // mov rcx, [rcx+0B8h]
                "*????"
                // call PhysicsBody_ReadCurrentWorldPosition; Physics-body current XYZ: flags+352 bit 0x800 selects AABB center from virtual slot+128; otherwise reads matrix translation from virtual slot+136. Output is caller float[3].
                "***" // mov rax, rbx
                "***?" // add rsp, 20h
                "*" // pop rbx
                "*"; // retn
        static_assert(sizeof(kPositionPattern) == sizeof(kPositionMask) - 1, "AOB/mask length mismatch");
        static_assert(sizeof(kPositionPattern) == sizeof(kPositionMask) - 1,
                      "AOB length mismatch");
        // CharacterMover integration RVA 0x64BC10; ABI RCX / XMM1 / R8.
        // Current-build unique entry signature; a mismatch keeps the feature uninstalled.
        static constexpr BYTE kMovementPattern[] = {
            0x48, 0x8B, 0xC4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x68, 0x18, 0x48,
            0x89, 0x70, 0x20, 0x57, 0x48, 0x81, 0xEC, 0xF0, 0x00, 0x00, 0x00, 0x0F,
            0x29, 0x70, 0xE8, 0x0F, 0x29, 0x78, 0xD8, 0x44, 0x0F, 0x29, 0x40, 0xC8,
            0x44, 0x0F, 0x29, 0x48, 0xB8, 0x44, 0x0F, 0x29, 0x50, 0xA8, 0x44, 0x0F,
            0x29, 0x58, 0x98, 0x44, 0x0F, 0x29, 0x60, 0x88, 0x44, 0x0F, 0x29, 0x6C,
            0x24, 0x70, 0x44, 0x0F, 0x29, 0x74, 0x24, 0x60, 0x44, 0x0F, 0x29, 0x7C,
            0x24, 0x50, 0x48, 0x8B, 0x05, 0xEF, 0x85, 0x5C, 0x01, 0x48, 0x33, 0xC4,
            0x48, 0x89, 0x44, 0x24, 0x40, 0x48, 0x8B, 0x81, 0xB0, 0x00, 0x00, 0x00,
            0x33, 0xED, 0x48, 0x89, 0x81, 0xB8, 0x00, 0x00, 0x00, 0x0F, 0x28, 0xE9,
            0x48, 0x8B, 0x81, 0x00, 0x01, 0x00, 0x00, 0x48, 0x8B, 0xD9, 0xF3, 0x0F,
            0x11, 0x4C, 0x24, 0x28,
        };
        static constexpr char kMovementMask[] =
                "*****************************************************************************????*******************************************";
        static_assert(sizeof(kMovementPattern) == sizeof(kMovementMask) - 1,
                      "Movement AOB/mask length mismatch");
        using MovementFn = void(__fastcall *)(uintptr_t, float, const float *);

        using PositionFn = float *(__fastcall *)(uintptr_t, float *);
        using PrepareFn = void(__fastcall *)(uintptr_t);
        using FlushFn = char(__fastcall *)(uintptr_t);
        using HostFn = void(__fastcall *)(uintptr_t, const void *);

        struct RequestMessage
        {
            uintptr_t vtable;
            unsigned int messageId;
            unsigned int reserved;
            unsigned short playerId;
            unsigned char selection1;
            unsigned char selection2;
            float position[3];
            unsigned int sceneId;
        };

        static_assert(sizeof(void *) == 8 && sizeof(RequestMessage) == 40,
                      "Revive requires the verified x64 message layout");

        static RetainedDetour s_RequestDetour = {};
        static RetainedDetour s_FlushDetour = {};
        static RetainedDetour s_MovementDetour = {};
        static uintptr_t s_MovementAddress = 0;
        static SRWLOCK s_MovementLock = SRWLOCK_INIT;

        struct MovementHold
        {
            uintptr_t manager = 0, session = 0, actor = 0, mover = 0;
            uint32_t appliedTime = 0;
            ULONGLONG started = 0;
        };

        static MovementHold s_MovementHold = {};
        static SRWLOCK s_LifecycleLock = SRWLOCK_INIT;
        static SRWLOCK s_SendLock = SRWLOCK_INIT;
        static uintptr_t s_RequestAddress = 0, s_SerializeAddress = 0;
        static uintptr_t s_FlushAddress = 0, s_PositionAddress = 0;
        static uintptr_t s_ProfileSlot = 0, s_PrototypeSlot = 0, s_HostAddress = 0;
        static ULONGLONG s_LastResolve = 0;
        static volatile LONG s_Enabled = 0, s_Pending = 0, s_Active = 0;
        static volatile LONG s_GameThreadId = 0;
        static volatile LONG s_Repeat = 1, s_Interval = 1000;
        static volatile LONG s_Status = static_cast<LONG>(ReviveStatus::Off);
        static volatile LONG64 s_LastSend = 0;
        static volatile LONG64 s_LastRepeatSend = 0;
        // While enabled, accessed under s_SendLock. Do not key this to an actor: a
        // normal respawn can replace that actor while a condition remains true.
        static ReviveConditions::EdgeState s_ConditionLatch = {};
        static uintptr_t s_ConditionManager = 0, s_ConditionSession = 0;

        static void SetStatus(ReviveStatus status)
        {
            InterlockedExchange(&s_Status, static_cast<LONG>(status));
        }

        static uintptr_t ReadRipSlot(uintptr_t instruction, int displacementOffset,
                                     int instructionLength)
        {
            int displacement = 0;
            if (Memory::ReadMemoryBlock(instruction + displacementOffset, &displacement,
                                        sizeof(displacement)) != sizeof(displacement))
                return 0;
            return instruction + instructionLength + static_cast<int64_t>(displacement);
        }

        static bool ResolveAddresses()
        {
            if (s_RequestAddress && s_ProfileSlot &&
                s_PrototypeSlot && s_HostAddress && s_SerializeAddress && s_FlushAddress &&
                s_PositionAddress && s_MovementAddress)
                return true;
            const ULONGLONG now = GetTickCount64();
            if (s_LastResolve && now - s_LastResolve < 5000)
            {
                SetLastError(ERROR_RETRY);
                return false;
            }
            s_LastResolve = now;
            if (!s_RequestAddress)
                s_RequestAddress = Memory::FindUniquePattern(GAME_MODULE, kRequestPattern, kRequestMask);
            if (!s_HostAddress)
                s_HostAddress = Memory::FindUniquePattern(GAME_MODULE, kHostPattern, kHostMask);
            if (!s_FlushAddress)
                s_FlushAddress = Memory::FindUniquePattern(GAME_MODULE, kFlushPattern, kFlushMask);
            if (!s_SerializeAddress)
                s_SerializeAddress = Memory::FindUniquePattern(GAME_MODULE, kSerializePattern, kSerializeMask);
            if (!s_PositionAddress)
                s_PositionAddress = Memory::FindUniquePattern(GAME_MODULE, kPositionPattern, kPositionMask);
            if (!s_MovementAddress)
                s_MovementAddress = Memory::FindUniquePattern(GAME_MODULE, kMovementPattern, kMovementMask);
            if (!s_ProfileSlot)
            {
                const uintptr_t match = Memory::FindUniquePattern(GAME_MODULE, kProfilePattern, kProfileMask);
                if (match) s_ProfileSlot = ReadRipSlot(match, 3, 7);
            }
            if (s_RequestAddress && !s_PrototypeSlot)
                s_PrototypeSlot = ReadRipSlot(s_RequestAddress + 31, 3, 7);
            if (!s_RequestAddress || !s_ProfileSlot ||
                !s_PrototypeSlot || !s_HostAddress || !s_SerializeAddress || !s_FlushAddress ||
                !s_PositionAddress || !s_MovementAddress)
            {
                SetStatus(ReviveStatus::SignatureMissing);
                SetLastError(ERROR_NOT_FOUND);
                return false;
            }
            return true;
        }

        struct LocalContext
        {
            uintptr_t manager, actor, comms, profile, writer, prototype;
            unsigned int playerId, state, selection1, selection2;
            bool authority;
            uint8_t respawnPending, explicitRespawn;
        };

        struct CurrentPose
        {
            float position[3];
            unsigned int sceneId;
        };

        static bool IsFiniteFloat(float value)
        {
            unsigned int bits = 0;
            CopyMemory(&bits, &value, sizeof(bits));
            return (bits & 0x7F800000u) != 0x7F800000u;
        }

        static bool ValidatePosition(uintptr_t manager, const float *position)
        {
            float map[9] = {};
            // min XYZ, max XYZ, then quantization scales: same fields used by ID109.
            if (Memory::ReadMemoryBlock(manager + 44892, map, sizeof(map)) != sizeof(map))
                return false;
            for (unsigned int i = 0; i < 3; ++i)
            {
                if (!IsFiniteFloat(position[i]) || !IsFiniteFloat(map[i]) ||
                    !IsFiniteFloat(map[i + 3]) || !IsFiniteFloat(map[i + 6]) ||
                    map[i + 3] <= map[i] || map[i + 6] <= 0.0f ||
                    position[i] < map[i] || position[i] > map[i + 3])
                    return false;
                const float quantized = (position[i] - map[i]) * map[i + 6];
                // The native serializer stores only 16 bits; refuse wraparound.
                if (!IsFiniteFloat(quantized) || quantized < 0.0f || quantized > 65535.0f)
                    return false;
            }
            return true;
        }

        static bool ReadActor(LocalContext &c, uintptr_t expectedManager)
        {
            c = {};
            const uintptr_t slot = Memory::ResolveAddress(SPECTATOR_BASE);
            uintptr_t begin = 0, end = 0;
            uint8_t multiplayer = 0;
            if (!slot || !Memory::SafeReadPtr(slot, c.manager) || !c.manager ||
                (expectedManager && expectedManager != c.manager) ||
                !Memory::SafeReadByte(c.manager + 188, multiplayer) || !multiplayer ||
                !Memory::SafeReadInt(c.manager + 0x15C8, c.playerId) || c.playerId > 0x7FFF ||
                !Memory::SafeReadPtr(c.manager + 0x1F18, begin) || !begin ||
                !Memory::SafeReadPtr(c.manager + 0x1F20, end) ||
                end < begin || (end - begin) % sizeof(uintptr_t) ||
                c.playerId >= (end - begin) / sizeof(uintptr_t) ||
                !Memory::SafeReadPtr(begin + sizeof(uintptr_t) * c.playerId, c.actor) || !c.actor ||
                !Memory::SafeReadInt(c.actor + 1848, c.state) ||
                !Memory::SafeReadByte(c.actor + 1446, c.respawnPending) ||
                !Memory::SafeReadByte(c.actor + 2040, c.explicitRespawn))
            {
                SetStatus(ReviveStatus::NoCharacter);
                return false;
            }
            if (!Memory::SafeReadPtr(c.manager + 16, c.comms) || !c.comms)
            {
                SetStatus(ReviveStatus::NoNetwork);
                return false;
            }
            return true;
        }

        static bool ReadWorldPosition(uintptr_t actor, float *position)
        {
            // Execute on the game thread. Match the engine's current-position branch,
            // including physics-backed actors; do not fall back to stale cached XYZ.
            __try
            {
                return s_PositionAddress &&
                       reinterpret_cast<PositionFn>(s_PositionAddress)(actor, position) == position;
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        static bool ReadCurrentPose(const LocalContext &c, CurrentPose &pose)
        {
            pose = {};
            uintptr_t scene = 0;
            pose.sceneId = 0xFFFFFFFFu;
            // Read the engine's current world position afresh for EVERY submission.
            // No saved-respawn or history fallback.
            if (!ReadWorldPosition(c.actor, pose.position) ||
                !Memory::SafeReadPtr(c.actor + 336, scene) ||
                (scene && !Memory::SafeReadInt(scene + 616, pose.sceneId)) ||
                !ValidatePosition(c.manager, pose.position))
            {
                SetStatus(ReviveStatus::NoPosition);
                return false;
            }
            // The receive/apply path resolves message+32 against scene+616, then
            // attaches the actor to that scene. This field is NOT actor+108 yaw.
            return true;
        }

        // Diagnostics use the existing Debug log channel and never alter a reply or
        // use saved positions as request input. Fields below are owned by the game
        // callback while s_SendLock is held.
#ifndef NDEBUG
        static uintptr_t s_ObservedActor = 0, s_ObservedManager = 0;
        static uint32_t s_ObservedRespawnTime = 0;
        static uint8_t s_ObservedPending = 0;
#endif
        static void TraceEvent(const char *event, const LocalContext &c,
                               const CurrentPose *submittedPose = nullptr)
        {
#ifndef NDEBUG
            uint8_t pending = 0, explicitRespawn = 0;
            uint32_t currentBits[3] = {}, savedBits[3] = {}, sceneId = 0xFFFFFFFFu;
            float position[3] = {};
            uintptr_t scene = 0;
            Memory::SafeReadByte(c.actor + 1446, pending);
            Memory::SafeReadByte(c.actor + 2040, explicitRespawn);
            if (ReadWorldPosition(c.actor, position))
                CopyMemory(currentBits, position, sizeof(currentBits));
            Memory::ReadMemoryBlock(c.actor + 1992, savedBits, sizeof(savedBits));
            if (Memory::SafeReadPtr(c.actor + 336, scene) && scene)
                Memory::SafeReadInt(scene + 616, sceneId);
            const ULONGLONG last = static_cast<ULONGLONG>(
                InterlockedCompareExchange64(&s_LastSend, 0, 0));
            char message[192] = {};
            wsprintfA(message, "event=%s age=%I64u state=%u pending=%u explicit=%u",
                      event, last ? GetTickCount64() - last : 0, c.state,
                      static_cast<unsigned int>(pending), static_cast<unsigned int>(explicitRespawn));
            DllLogger::Log("REVIVE", message);
            // IEEE-754 float bits keep precise coordinates without any CRT formatting.
            wsprintfA(message, "cur=%08X,%08X,%08X saved=%08X,%08X,%08X scene=%08X",
                      currentBits[0], currentBits[1], currentBits[2],
                      savedBits[0], savedBits[1], savedBits[2], sceneId);
            DllLogger::Log("REVIVE", message);
            if (submittedPose)
            {
                uint32_t sentBits[3] = {};
                CopyMemory(sentBits, submittedPose->position, sizeof(sentBits));
                wsprintfA(message, "sent=%08X,%08X,%08X scene=%08X",
                          sentBits[0], sentBits[1], sentBits[2], submittedPose->sceneId);
                DllLogger::Log("REVIVE", message);
            }
#endif
        }

        static void ObserveRespawn(const LocalContext &c)
        {
#ifndef NDEBUG
            uint32_t appliedTime = 0;
            if (!Memory::SafeReadInt(c.actor + 1460, appliedTime)) return;
            if (s_ObservedActor != c.actor || s_ObservedManager != c.manager)
            {
                s_ObservedActor = c.actor;
                s_ObservedManager = c.manager;
                s_ObservedRespawnTime = appliedTime;
                s_ObservedPending = c.respawnPending;
                TraceEvent("actor", c);
                return;
            }
            // +1460 is written by the actual native respawn application, whereas
            // +1446 only means scheduled. A disappearing pending flag alone is not ACK.
            if (appliedTime != s_ObservedRespawnTime)
                TraceEvent("applied", c);
            else if (c.respawnPending && !s_ObservedPending)
                TraceEvent(c.explicitRespawn ? "reply-pending" : "spawn-pending", c);
            else if (!c.respawnPending && s_ObservedPending)
                TraceEvent("pending-cleared", c);
            s_ObservedRespawnTime = appliedTime;
            s_ObservedPending = c.respawnPending;
#endif
        }

        static bool ReadSendContext(LocalContext &c)
        {
            uint8_t authority = 0;
            if (!Memory::SafeReadByte(c.comms + 516, authority))
            {
                SetStatus(ReviveStatus::NoNetwork);
                return false;
            }
            if (!Memory::SafeReadPtr(s_ProfileSlot, c.profile) || !c.profile ||
                !Memory::SafeReadInt(c.profile + 0x590, c.selection1) ||
                !Memory::SafeReadInt(c.profile + 0x58C, c.selection2) ||
                c.selection1 > 255 || c.selection2 > 255 ||
                !Memory::SafeReadPtr(s_PrototypeSlot, c.prototype) || !c.prototype)
            {
                SetStatus(ReviveStatus::NoProfile);
                return false;
            }
            c.authority = authority != 0;
            if (!c.authority)
            {
                uint32_t used = 0, limit = 0;
                uint8_t overflow = 0;
                uintptr_t buffer = 0;
                if (!Memory::SafeReadPtr(c.manager + 408, c.writer) || !c.writer ||
                    !Memory::SafeReadPtr(c.writer + 8, buffer) || !buffer ||
                    !Memory::SafeReadInt(c.writer + 16, used) ||
                    !Memory::SafeReadInt(c.writer + 20, limit) ||
                    !Memory::SafeReadByte(c.writer + 25, overflow) || overflow ||
                    used > limit || limit - used < 15)
                {
                    SetStatus(ReviveStatus::WriterBusy);
                    return false;
                }
            }
            return true;
        }

        static bool Submit(const LocalContext &c, const CurrentPose &pose)
        {
            __try
            {
                if (c.authority)
                {
                    RequestMessage message = {};
                    if (!Memory::SafeReadPtr(c.prototype, message.vtable) || !message.vtable)
                        return false;
                    message.messageId = 109;
                    message.playerId = static_cast<unsigned short>(c.playerId);
                    message.selection1 = static_cast<unsigned char>(c.selection1);
                    message.selection2 = static_cast<unsigned char>(c.selection2);
                    CopyMemory(message.position, pose.position, sizeof(message.position));
                    message.sceneId = pose.sceneId;
                    reinterpret_cast<HostFn>(s_HostAddress)(c.manager, &message);
                } else
                {
                    uintptr_t prototype = c.prototype, table = 0, prepare = 0;
                    uint32_t before = 0, after = 0;
                    uint8_t overflow = 0;
                    if (!s_SerializeAddress ||
                        !Memory::SafeReadPtr(prototype, table) || !table ||
                        !Memory::SafeReadPtr(table + 16, prepare) || !prepare ||
                        !Memory::SafeReadInt(c.writer + 16, before))
                        return false;
                    // Mirror the prototype preparation in the native four-argument wrapper.
                    reinterpret_cast<PrepareFn>(prepare)(prototype);
                    if (!Memory::SafeReadPtr(s_PrototypeSlot, prototype) || !prototype)
                        return false;
                    // The wrapper reads actor+1992 (saved respawn coordinates). Bypass that
                    // coordinate lookup and supply the local actor's CURRENT world position.
                    reinterpret_cast<SerializeFn>(s_SerializeAddress)(
                        prototype, c.writer, static_cast<unsigned short>(c.playerId),
                        static_cast<unsigned char>(c.selection1),
                        static_cast<unsigned char>(c.selection2), pose.position,
                        pose.sceneId);
                    if (!Memory::SafeReadInt(c.writer + 16, after) || after < before ||
                        after - before != 15 ||
                        !Memory::SafeReadByte(c.writer + 25, overflow) || overflow)
                        return false;
                }
                // Mirror Game_RequestLocalRespawnWithPosition's request marker. Otherwise
                // the native death timer may also queue ID100, which selects a spawn point.
                if (!Memory::WriteInt(c.manager + 44880, 0xFFFFFFFFu))
                {
                    DllLogger::Log("REVIVE", "could not clear the ordinary respawn timer");
                    return false;
                }
                return true; // Locally submitted, not a server acknowledgement.
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
                SetLastError(ERROR_INVALID_ADDRESS);
                return false;
            }
        }

        // Configuration is published by the menu thread and sampled as one value by
        // the game-thread flush hook; never read the editable UI fields in the hook.
        static SRWLOCK s_ConditionsLock = SRWLOCK_INIT;
        static ReviveConditions::Config s_Conditions = {};

        static ReviveConditions::Config ReadConditions()
        {
            AcquireSRWLockShared(&s_ConditionsLock);
            const auto result = s_Conditions;
            ReleaseSRWLockShared(&s_ConditionsLock);
            return result;
        }

        template<typename T>
        static bool ReadConditionField(uintptr_t base, uintptr_t offset, T &out)
        {
            constexpr uintptr_t maximum = 0x7FFFFFFFFFFFULL;
            return base >= 0x10000 && base < maximum && offset <= maximum - base &&
                   sizeof(T) <= maximum - (base + offset) &&
                   Memory::ReadMemoryBlock(base + offset, &out, sizeof(out)) == sizeof(out);
        }

        // Resolve the component type from its verified constant-return getter bytes,
        // not a call through a foreign vtable. Both native getters are B8 hash C3.
        static uintptr_t FindConditionComponent(uintptr_t actor, unsigned hash)
        {
            uintptr_t begin = 0, end = 0;
            if (!ReadConditionField(actor, 0x160, begin) ||
                !ReadConditionField(actor, 0x168, end) || !begin || end < begin ||
                (end - begin) % sizeof(uintptr_t) || (end - begin) / sizeof(uintptr_t) > 256)
                return 0;
            for (uintptr_t p = begin; p < end; p += sizeof(uintptr_t))
            {
                uintptr_t component = 0, table = 0, getter = 0, owner = 0;
                BYTE code[6] = {};
                unsigned actual = 0;
                if (!ReadConditionField(p, 0, component) || !component ||
                    !ReadConditionField(component, 8, owner) || owner != actor ||
                    !ReadConditionField(component, 0, table) ||
                    !ReadConditionField(table, 0x50, getter) ||
                    Memory::ReadMemoryBlock(getter, code, sizeof(code)) != sizeof(code) ||
                    code[0] != 0xB8 || code[5] != 0xC3)
                    continue;
                CopyMemory(&actual, code + 1, sizeof(actual));
                if (actual == hash) return component;
            }
            return 0;
        }

        static bool ReadConditionTeam(uintptr_t actor, unsigned &team)
        {
            uintptr_t overrideComponent = 0;
            if (!ReadConditionField(actor, 0xB0, overrideComponent)) return false;
            if (!overrideComponent)
            {
                if (!ReadConditionField(actor, 0xA0, team)) return false;
                team &= 0x7FFFFFFFu;
                return true;
            }
            // This is the same effective-team virtual used by the native warning path.
            // Called only on the native game thread, under the existing fault boundary.
            __try
            {
                uintptr_t table = 0, getter = 0;
                if (!ReadConditionField(overrideComponent, 0, table) ||
                    !ReadConditionField(table, 0xB0, getter) || !getter)
                    return false;
                team = reinterpret_cast<unsigned(__fastcall *)(uintptr_t)>(getter)(overrideComponent);
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        static bool ReadConditionCounter(const char *first, const char *second, unsigned &value)
        {
            const uintptr_t a = Memory::ResolveAddress(first), b = Memory::ResolveAddress(second);
            unsigned x = 0, y = 0;
            if (!a || !b || !Memory::SafeReadInt(a, x) || !Memory::SafeReadInt(b, y)) return false;
            x = CryptAmmo(x, SLOT1, DEC);
            y = CryptAmmo(y, SLOT2, DEC);
            if (x > 0x7FFFFFFFu || y > 0x7FFFFFFFu) return false;
            // Native duplicated counters use the smaller decoded value on disagreement.
            // Unknown reads still fail; do not mistake a missing type for zero.
            value = x < y ? x : y;
            return true;
        }

        static bool ReadEquippedGrenadeCount(const LocalContext &c, unsigned &value)
        {
            // Reuse features.cpp's existing expression roots and eight grenade chains.
            // Level+0x308 is the local weapon manager; +0x90 is its owning actor.
            uintptr_t level = 0, weaponManager = 0, owner = 0, entries = 0;
            unsigned index = 0, overrideIndex = 0;
            if (!ReadConditionField(Memory::ResolveAddress(LOCAL_PLAYER_BASE), 0, level) ||
                !ReadConditionField(level, 0x308, weaponManager) ||
                !ReadConditionField(weaponManager, 0x90, owner) || owner != c.actor ||
                !ReadConditionField(weaponManager, 0x1B0, overrideIndex) || overrideIndex != 0xFFFFFFFFu ||
                !ReadConditionField(weaponManager, 0x16C, index) || index > 4095 ||
                !ReadConditionField(weaponManager, 0x1B8, entries) || entries < 0x10000 ||
                entries >= 0x7FFFFFFFFFFFULL || index > (0x7FFFFFFFFFFFULL - entries) / 56)
                return false;
            // Native selected-grenade layout (RVA0x7BE2B0 / 0x7BDD30): 56-byte
            // entries, inline encrypted counter at +0, companion pointer at +8.
            // Match the existing SLOT2 expression to the SELECTED entry. Do not require
            // unloaded/unselected grenade types to resolve or have zero inventory.
            const uintptr_t selectedCounter = entries + 56 * static_cast<uintptr_t>(index);
            struct Pair
            {
                const char *first;
                const char *second;
            };
            const Pair pairs[] = {
                {FLASH_BANG_1_EXPR, FLASH_BANG_2_EXPR},
                {CONCUSSION_GRENADE_1_EXPR, CONCUSSION_GRENADE_2_EXPR},
                {IMPACT_GRENADE_1_EXPR, IMPACT_GRENADE_2_EXPR},
                {STICKY_MINE_1_EXPR, STICKY_MINE_2_EXPR}
            };
            for (const auto &pair: pairs)
            {
                if (Memory::ResolveAddress(pair.second) != selectedCounter) continue;
                if (!ReadConditionCounter(pair.first, pair.second, value)) return false;
                uintptr_t entriesAfter = 0, ownerAfter = 0;
                unsigned indexAfter = 0, overrideAfter = 0;
                return ReadConditionField(weaponManager, 0x1B8, entriesAfter) && entriesAfter == entries &&
                       ReadConditionField(weaponManager, 0x16C, indexAfter) && indexAfter == index &&
                       ReadConditionField(weaponManager, 0x1B0, overrideAfter) && overrideAfter == overrideIndex &&
                       ReadConditionField(weaponManager, 0x90, ownerAfter) && ownerAfter == c.actor &&
                       Memory::ResolveAddress(pair.second) == selectedCounter;
            }
            return false; // Unknown/unreadable selected type is not an empty inventory.
        }

        static bool ReadNearbyGrenade(const LocalContext &c, const CurrentPose &pose, float &nearest)
        {
            const uintptr_t player = FindConditionComponent(c.actor, 0x1CA2201Du);
            uintptr_t begin = 0, end = 0;
            unsigned localTeam = 0;
            if (!player || !ReadConditionTeam(c.actor, localTeam) ||
                !ReadConditionField(player, 0x6C0, begin) ||
                !ReadConditionField(player, 0x6C8, end) || end < begin ||
                (end - begin) % sizeof(uintptr_t) || (end - begin) / sizeof(uintptr_t) > 2048 ||
                (end != begin && !begin))
                return false;
            nearest = -1.0f;
            // Scan the native candidates, not the five display slots: the configured
            // distance must not be silently capped by the HUD's own radius/slot limit.
            for (uintptr_t p = begin; p < end; p += sizeof(uintptr_t))
            {
                uintptr_t object = 0, owner = 0;
                unsigned warning = 0, ownerTeam = 0;
                BYTE active = 0, deleted = 0, shown = 0, componentActive = 0;
                if (!ReadConditionField(p, 0, object) || !object || object == c.actor ||
                    !ReadConditionField(object, 0x278, active) || !active ||
                    !ReadConditionField(object, 0x279, deleted) || deleted ||
                    !ReadConditionField(object, 0x3C8, shown) || !shown)
                    continue;
                const uintptr_t grenade = FindConditionComponent(object, 0x50871627u);
                if (!grenade || !ReadConditionField(grenade, 0x19, componentActive) || !componentActive ||
                    !ReadConditionField(grenade, 0xE8, warning) || !warning ||
                    !ReadConditionField(grenade, 0x88, owner) ||
                    (!owner && !ReadConditionField(grenade, 0x80, owner)) || !owner || owner == c.actor ||
                    !ReadConditionTeam(owner, ownerTeam) || ownerTeam == localTeam)
                    continue;
                float position[3] = {};
                if (!ReadWorldPosition(object, position)) continue;
                const float x = position[0] - pose.position[0], y = position[1] - pose.position[1];
                const float z = position[2] - pose.position[2], d = x * x + y * y + z * z;
                if (IsFiniteFloat(d) && d >= 0.0f && (nearest < 0.0f || d < nearest)) nearest = d;
            }
            uintptr_t beginAfter = 0, endAfter = 0;
            return ReadConditionField(player, 0x6C0, beginAfter) && beginAfter == begin &&
                   ReadConditionField(player, 0x6C8, endAfter) && endAfter == end;
        }

        static bool ReadConditionSample(const LocalContext &c, const CurrentPose &pose,
                                        const ReviveConditions::Config &config,
                                        ReviveConditions::Sample &sample,
                                        uintptr_t &session)
        {
            const auto match = MultiplayerMatch::Capture();
            unsigned mode = 0;
            BYTE active = 0, deleted = 0;
            if (!match.active || match.manager != c.manager ||
                !ReadConditionField(c.manager, 0x1870, mode) || mode == 8 ||
                !ReadConditionField(c.actor, 0x278, active) || !active ||
                !ReadConditionField(c.actor, 0x279, deleted) || deleted)
                return false;
            uintptr_t health = 0;
            float encodedHealth = 0.0f;
            // Existing player/ESP contract stores actual HP+34, not a 0..100 percentage.
            sample.healthKnown = ReadConditionField(c.actor, 0x1A8, health) &&
                                 ReadConditionField(health, 0x28, encodedHealth) && IsFiniteFloat(encodedHealth);
            sample.health = encodedHealth - 34.0f;
            if (config.flags & ReviveConditions::Reserve)
            {
                if (config.weapons & ReviveConditions::Primary)
                    sample.primaryKnown = ReadConditionCounter(PRIMARY_TOTAL_AMMO_1_EXPR,
                                                               PRIMARY_TOTAL_AMMO_2_EXPR, sample.primaryReserve);
                if (config.weapons & ReviveConditions::Secondary)
                    sample.secondaryKnown = ReadConditionCounter(SECONDARY_TOTAL_AMMO_1_EXPR,
                                                                 SECONDARY_TOTAL_AMMO_2_EXPR, sample.secondaryReserve);
            }
            if (config.flags & ReviveConditions::Grenades)
                sample.grenadesKnown = ReadEquippedGrenadeCount(c, sample.grenadeCount);
            if (config.flags & ReviveConditions::Nearby)
                sample.nearbyKnown = ReadNearbyGrenade(c, pose, sample.distanceSquared);
            LocalContext after = {};
            const auto matchAfter = MultiplayerMatch::Capture();
            if (!matchAfter.active || matchAfter.manager != c.manager ||
                matchAfter.session != match.session ||
                !ReadActor(after, c.manager) || after.actor != c.actor || after.state != 3 ||
                after.respawnPending || !ReadConditionField(c.manager, 0x1870, mode) || mode == 8)
                return false;
            session = match.session;
            return true;
        }

        // Never cache an unchecked local actor. This snapshot follows the existing
        // MOVER_BASE -> PhysicsWorld -> mover vector, then verifies mover ownership.
        static bool ReadOwnedMover(const LocalContext &c, uintptr_t &mover)
        {
            uintptr_t world = 0, begin = 0, end = 0, owner = 0;
            mover = 0;
            return ReadConditionField(Memory::ResolveAddress(MOVER_BASE), 0, world) &&
                   ReadConditionField(world, 0x128, begin) && begin &&
                   ReadConditionField(world, 0x130, end) && end >= begin &&
                   (end - begin) >= sizeof(uintptr_t) &&
                   (end - begin) % sizeof(uintptr_t) == 0 &&
                   ReadConditionField(begin, 0, mover) && mover &&
                   ReadConditionField(mover, 0x100, owner) && owner == c.actor;
        }

        static bool WriteHeldVelocityZero(uintptr_t mover, uintptr_t actor)
        {
            // These are per-frame OUTPUTS, not configuration or an engine-owned freeze
            // flag. The next normal native step (or respawn reset) recomputes them.
            const float zero[3] = {};
            SIZE_T written = 0;
            if (!WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(mover + 0x160),
                                    zero, sizeof(zero), &written) || written != sizeof(zero))
                return false;
            written = 0;
            return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<void *>(actor + 0x7C),
                                      zero, sizeof(zero), &written) && written == sizeof(zero);
        }

        static void ClearMovementHold()
        {
            AcquireSRWLockExclusive(&s_MovementLock);
            s_MovementHold = {};
            ReleaseSRWLockExclusive(&s_MovementLock);
        }

        // Called under s_MovementLock, never acquires s_SendLock. Lifecycle teardown
        // can clear the hold without calling a native setter on a possibly old actor.
        static ReviveMovementHold::Release CheckMovementHoldLocked(const LocalContext *current)
        {
            if (!s_MovementHold.actor) return ReviveMovementHold::Release::Disabled;
            const bool enabled = InterlockedCompareExchange(&s_Enabled, 0, 0) != 0;
            uintptr_t mover = 0;
            const auto match = MultiplayerMatch::Capture();
            const bool same = current && match.active &&
                              current->manager == s_MovementHold.manager &&
                              current->comms == s_MovementHold.session &&
                              current->actor == s_MovementHold.actor && match.manager == current->manager &&
                              match.session == current->comms && ReadOwnedMover(*current, mover) &&
                              mover == s_MovementHold.mover;
            uint32_t applied = 0;
            const bool known = same && ReadConditionField(current->actor, 0x5B4, applied);
            const auto reason = ReviveMovementHold::Decide(enabled, same, known,
                                                           known && applied != s_MovementHold.appliedTime,
                                                           current && current->respawnPending != 0, GetTickCount64(),
                                                           s_MovementHold.started, ReviveMovementHold::TimeoutMs);
            if (reason != ReviveMovementHold::Release::Keep)
            {
                s_MovementHold = {};
#ifndef NDEBUG
                const char *event = reason == ReviveMovementHold::Release::Applied
                                        ? "movement-hold-applied"
                                        : reason == ReviveMovementHold::Release::Timeout
                                              ? "movement-hold-timeout"
                                              : "movement-hold-cancelled";
                DllLogger::Log("REVIVE", event);
#endif
            }
            return reason;
        }

        static bool MovementHoldPending(const LocalContext &current)
        {
            AcquireSRWLockExclusive(&s_MovementLock);
            const bool held = s_MovementHold.actor &&
                              CheckMovementHoldLocked(&current) == ReviveMovementHold::Release::Keep;
            ReleaseSRWLockExclusive(&s_MovementLock);
            return held;
        }

        static bool BeginMovementHold(const LocalContext &c)
        {
            uintptr_t mover = 0, player = 0, owner = 0, dynamicBody = 0;
            uint32_t movementState = 0, applied = 0;
            BYTE playerEnabled = 0, physicsPosition = 0;
            const auto match = MultiplayerMatch::Capture();
            if (!match.active || match.manager != c.manager || match.session != c.comms ||
                !ReadOwnedMover(c, mover) ||
                !ReadConditionField(c.actor, 0x4B0, player) || !player ||
                !ReadConditionField(player, 8, owner) || owner != c.actor ||
                !ReadConditionField(player, 0x19, playerEnabled) || !playerEnabled ||
                !ReadConditionField(player, 0x140, movementState) ||
                !ReviveMovementHold::IsOrdinaryOnFoot(movementState) ||
                !ReadConditionField(c.actor, 0x370, dynamicBody) || dynamicBody ||
                !ReadConditionField(c.actor, 0x178, physicsPosition) || physicsPosition ||
                !ReadConditionField(c.actor, 0x5B4, applied))
                return false;
            // The skipped integrator's cached output must already match the actor pose;
            // otherwise a stale mover output could snap the character before the request.
            float actorPosition[3] = {}, moverPosition[3] = {};
            if (Memory::ReadMemoryBlock(c.actor + 0x58, actorPosition, sizeof(actorPosition)) !=
                sizeof(actorPosition) ||
                Memory::ReadMemoryBlock(mover + 0x6C, moverPosition, sizeof(moverPosition)) !=
                sizeof(moverPosition))
                return false;
            for (unsigned i = 0; i < 3; ++i)
            {
                const float difference = actorPosition[i] - moverPosition[i];
                if (!IsFiniteFloat(actorPosition[i]) || !IsFiniteFloat(moverPosition[i]) ||
                    difference < -0.01f || difference > 0.01f)
                    return false;
            }
            AcquireSRWLockExclusive(&s_MovementLock);
            s_MovementHold.manager = c.manager;
            s_MovementHold.session = c.comms;
            s_MovementHold.actor = c.actor;
            s_MovementHold.mover = mover;
            s_MovementHold.appliedTime = applied;
            s_MovementHold.started = GetTickCount64();
            // Already zero the advertised velocity before the outgoing writer is flushed.
            const bool ok = WriteHeldVelocityZero(mover, c.actor);
            if (!ok) s_MovementHold = {};
            ReleaseSRWLockExclusive(&s_MovementLock);
            return ok;
        }

        static void __fastcall MovementHook(uintptr_t mover, float seconds,
                                            const float *desiredVelocity)
        {
            InterlockedIncrement(&s_Active);
            __try
            {
                bool hold = false;
                AcquireSRWLockExclusive(&s_MovementLock);
                __try
                {
                    if (s_MovementHold.actor && mover == s_MovementHold.mover)
                    {
                        LocalContext current = {};
                        const bool readable = ReadActor(current, s_MovementHold.manager);
                        hold = CheckMovementHoldLocked(readable ? &current : nullptr) ==
                               ReviveMovementHold::Release::Keep;
                        if (hold && !WriteHeldVelocityZero(mover, current.actor))
                        {
                            s_MovementHold = {};
                            hold = false;
                        }
                    }
                } __finally
                {
                    ReleaseSRWLockExclusive(&s_MovementLock);
                }
                if (!hold)
                    reinterpret_cast<MovementFn>(s_MovementDetour.trampoline)(mover, seconds, desiredVelocity);
            } __finally
            {
                InterlockedDecrement(&s_Active);
            }
        }

        static void ProcessPending(uintptr_t flushManager = 0)
        {
            if (!InterlockedCompareExchange(&s_Enabled, 0, 0)) return;
            const bool pending = InterlockedCompareExchange(&s_Pending, 0, 0) != 0;
            if (!TryAcquireSRWLockExclusive(&s_SendLock)) return;
            __try
            {
                const auto config = ReadConditions();
                // Unchecking a condition rearms that condition, even without a local actor.
                s_ConditionLatch.consumed &= config.flags;
                LocalContext context = {};
                if (!ReadActor(context, flushManager))
                {
                    ClearMovementHold();
#ifndef NDEBUG
                    if (s_ObservedActor) DllLogger::Log("REVIVE", "event=context-lost");
                    s_ObservedActor = s_ObservedManager = 0;
#endif
                    InterlockedExchange(&s_Pending, 0);
                    return;
                }
                ObserveRespawn(context);
                // Keep lifecycle/network updates running; only movement integration pauses.
                // A cleared pending bit alone is not a completed respawn acknowledgement.
                if (MovementHoldPending(context))
                {
                    SetStatus(ReviveStatus::RespawnPending);
                    return;
                }
                // Native enabled-player eligibility, NOT a death/alive predicate.
                if (context.state != 3)
                {
                    InterlockedExchange(&s_Pending, 0);
                    SetStatus(ReviveStatus::NotDead);
                    return;
                }
                // ID108 schedules a later application. Do not append a new, different
                // position while that accepted respawn is pending. Retain manual requests;
                // automatic repetition resumes after the native pending flag clears.
                if (context.respawnPending)
                {
                    SetStatus(ReviveStatus::RespawnPending);
                    return;
                }
                if (GetStatus() == static_cast<int>(ReviveStatus::RespawnPending))
                    SetStatus(ReviveStatus::Ready);
                const bool repeatEnabled = InterlockedCompareExchange(&s_Repeat, 0, 0) != 0;
                if (!pending && !repeatEnabled && !config.flags) return;
                const ULONGLONG now = GetTickCount64();
                const ULONGLONG lastRepeat = static_cast<ULONGLONG>(
                    InterlockedCompareExchange64(&s_LastRepeatSend, 0, 0));
                const bool periodic = ReviveConditions::RepeatDue(repeatEnabled, now, lastRepeat,
                                                                  static_cast<unsigned>(InterlockedCompareExchange(
                                                                      &s_Interval, 0, 0)));
                if (!pending && !periodic && !config.flags) return;
                CurrentPose pose = {};
                if (!ReadCurrentPose(context, pose))
                {
                    InterlockedExchange(&s_Pending, 0);
                    return;
                }
                // Sample even on a manual/timer tick so simultaneous sources coalesce.
                // Unknown/context-loss/pending frames preserve consumed edges, not rearm.
                unsigned matched = 0, edges = 0;
                ReviveConditions::Sample sample;
                uintptr_t session = 0;
                if (config.flags && ReadConditionSample(context, pose, config, sample, session))
                {
                    if (s_ConditionManager != context.manager || s_ConditionSession != session)
                    {
                        s_ConditionLatch.consumed = 0;
                        s_ConditionManager = context.manager;
                        s_ConditionSession = session;
                    }
                    // Total-ammo selection uses OR; the combined condition stays edge-latched.
                    matched = ReviveConditions::EvaluateMask(config, sample);
                    edges = ReviveConditions::PendingEdges(s_ConditionLatch, config.flags,
                                                           matched, ReviveConditions::KnownMask(config, sample));
                }
                const bool condition = edges != 0;
                if (!ReviveConditions::ShouldSubmit(pending, periodic, condition))
                {
                    SetStatus(ReviveStatus::ConditionsWaiting);
                    return;
                }
                if (!ReadSendContext(context))
                {
                    if (pending && GetStatus() != static_cast<int>(ReviveStatus::WriterBusy))
                        InterlockedExchange(&s_Pending, 0);
                    return;
                }
                // Activate the movement gate BEFORE the request and re-sample current XYZ.
                // Unsupported/special movement never submits an unprotected request.
                if (!BeginMovementHold(context))
                {
                    SetStatus(ReviveStatus::Error);
                    SetLastError(ERROR_NOT_READY);
                    return;
                }
                if (!ReadCurrentPose(context, pose))
                {
                    ClearMovementHold();
                    return;
                }
                InterlockedExchange(&s_Pending, 0);
                InterlockedExchange64(&s_LastSend, static_cast<LONG64>(now));
                if (periodic)
                    InterlockedExchange64(&s_LastRepeatSend, static_cast<LONG64>(now));
                // Consume before the one request attempt, including synchronous callbacks
                // and send failure. Writer-not-ready above has not attempted a request yet.
                ReviveConditions::ConsumeEdges(s_ConditionLatch, matched);
                const ULONGLONG fadeTicket = RespawnFade::Arm(RespawnFade::ReviveClient);
                const bool submitted = Submit(context, pose);
                if (!submitted)
                {
                    if (fadeTicket) RespawnFade::Cancel(RespawnFade::ReviveClient, fadeTicket);
                    ClearMovementHold();
                }
                SetStatus(submitted ? ReviveStatus::Requested : ReviveStatus::Error);
                TraceEvent(submitted ? "submitted" : "submit-failed", context, &pose);
            } __finally
            {
                ReleaseSRWLockExclusive(&s_SendLock);
            }
        }

        static __int64 __fastcall RequestHook(uintptr_t manager, unsigned short playerId,
                                              unsigned char selection1,
                                              unsigned char selection2)
        {
            InterlockedIncrement(&s_Active);
            AcquireSRWLockExclusive(&s_SendLock);
            __try
            {
                if (InterlockedCompareExchange(&s_Enabled, 0, 0))
                    InterlockedExchange64(&s_LastSend, static_cast<LONG64>(GetTickCount64()));
                return reinterpret_cast<RequestFn>(s_RequestDetour.trampoline)(
                    manager, playerId, selection1, selection2);
            } __finally
            {
                ReleaseSRWLockExclusive(&s_SendLock);
                InterlockedDecrement(&s_Active);
            }
        }

        static char __fastcall FlushHook(uintptr_t manager)
        {
            InterlockedExchange(&s_GameThreadId, static_cast<LONG>(GetCurrentThreadId()));
            InterlockedIncrement(&s_Active);
            __try
            {
                // Native actor/movement updates have completed. Sample the current pose
                // immediately before finalizing the writers and queueing their packets.
                ProcessPending(manager);
                return reinterpret_cast<FlushFn>(s_FlushDetour.trampoline)(manager);
            } __finally
            {
                InterlockedDecrement(&s_Active);
            }
        }

        static bool WaitForIdle()
        {
            const ULONGLONG start = GetTickCount64();
            while (InterlockedCompareExchange(&s_Active, 0, 0))
            {
                if (GetTickCount64() - start >= 3000)
                {
                    SetLastError(ERROR_TIMEOUT);
                    return false;
                }
                Sleep(1);
            }
            return true;
        }

        static bool DisableLocked()
        {
            InterlockedExchange(&s_Enabled, 0);
            ClearMovementHold(); // No native setter or old-object writes during teardown.
            RespawnFade::Cancel(RespawnFade::ReviveClient);
            InterlockedExchange(&s_Pending, 0);
            SetStatus(ReviveStatus::Off);
            const bool movementOff = RetainedDetourDisable(&s_MovementDetour) != FALSE;
            const DWORD movementError = GetLastError();
            const bool flushOff = RetainedDetourDisable(&s_FlushDetour) != FALSE;
            const DWORD flushError = GetLastError();
            const bool requestOff = RetainedDetourDisable(&s_RequestDetour) != FALSE;
            const DWORD requestError = GetLastError();
            const bool fadeOff = RespawnFade::Release(RespawnFade::ReviveClient);
            const DWORD fadeError = GetLastError();
            if (!fadeOff)
            {
                SetLastError(fadeError);
                return false;
            }
            if (!movementOff || !flushOff || !requestOff)
            {
                SetLastError(!movementOff ? movementError : (!flushOff ? flushError : requestError));
                return false;
            }
            // Never join the current flush callback from nested game work:
            // entries are restored now, and the checked controller retries after return.
            if (InterlockedCompareExchange(&s_Active, 0, 0) &&
                static_cast<DWORD>(InterlockedCompareExchange(&s_GameThreadId, 0, 0)) ==
                GetCurrentThreadId())
            {
                SetLastError(ERROR_BUSY);
                return false;
            }
            // Entry restoration alone is insufficient for DLL unload.
            return WaitForIdle();
        }
    } // namespace

    void Run()
    {
        const auto config = ReviveConditions::Normalize(conditions);
        AcquireSRWLockExclusive(&s_ConditionsLock);
        s_Conditions = config;
        ReleaseSRWLockExclusive(&s_ConditionsLock);
        // Movement hold needs the active-session snapshot even with no conditions.
        MultiplayerMatch::Prime();
        const LONG repeatValue = repeat ? 1 : 0;
        if (InterlockedExchange(&s_Repeat, repeatValue) != repeatValue)
            InterlockedExchange64(&s_LastRepeatSend, 0);
        InterlockedExchange(&s_Interval, ConfigValidation::ReviveInterval(intervalMs));
        if (MenuSharedState *ms = UIMenu::GetMenuSharedState())
            InterlockedExchange(&ms->reviveStatus, GetStatus());
    }

    void Trigger()
    {
        InterlockedExchange(&s_Pending, 1);
    }

    bool TryInstall()
    {
        AcquireSRWLockExclusive(&s_LifecycleLock);
        bool ok = IsRunning();
        if (!ok)
        {
            SetStatus(ReviveStatus::Waiting);
            if (ResolveAddresses())
            {
                // Request begins with a complete 5-byte MOV. Flush begins with
                // 2-byte PUSH + 4-byte SUB; its verified overwrite span is 6 bytes.
                ok = RetainedDetourEnable(&s_RequestDetour, s_RequestAddress,
                                          reinterpret_cast<void *>(&RequestHook), 5) &&
                     RetainedDetourEnable(&s_FlushDetour, s_FlushAddress,
                                          reinterpret_cast<void *>(&FlushHook), 6) &&
                     // Two complete instructions: MOV RAX,RSP (3) + MOV [RAX+10h],RBX (4).
                     RetainedDetourEnable(&s_MovementDetour, s_MovementAddress,
                                          reinterpret_cast<void *>(&MovementHook), 7) &&
                     RespawnFade::Acquire(RespawnFade::ReviveClient);
                if (ok)
                {
                    ClearMovementHold();
                    InterlockedExchange64(&s_LastSend, 0);
                    InterlockedExchange64(&s_LastRepeatSend, 0);
                    s_ConditionLatch.consumed = 0;
                    s_ConditionManager = s_ConditionSession = 0;
                    InterlockedExchange(&s_Enabled, 1);
                    SetStatus(ReviveStatus::Ready);
                } else
                {
                    const DWORD error = GetLastError();
                    DisableLocked();
                    SetLastError(error);
                    SetStatus(ReviveStatus::Error);
                    DllLogger::Log("REVIVE", "hook installation failed");
                }
            }
        }
        const DWORD error = GetLastError();
        ReleaseSRWLockExclusive(&s_LifecycleLock);
        SetLastError(error);
        return ok;
    }

    bool TryUninstall()
    {
        AcquireSRWLockExclusive(&s_LifecycleLock);
        const bool ok = DisableLocked();
        const DWORD error = GetLastError();
        ReleaseSRWLockExclusive(&s_LifecycleLock);
        SetLastError(error);
        return ok;
    }

    void Install()
    {
        (void) TryInstall();
    }

    void Uninstall()
    {
        (void) TryUninstall();
    }

    bool IsRunning()
    {
        return InterlockedCompareExchange(&s_Enabled, 0, 0) != 0;
    }

    int GetStatus()
    {
        return static_cast<int>(InterlockedCompareExchange(&s_Status, 0, 0));
    }
}
