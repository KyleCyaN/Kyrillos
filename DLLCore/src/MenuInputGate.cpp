#include "MenuInputGate.h"
#include "../../Shared/AutoTriggerMode.h"
#include "NativeMenuInput.h"
#include "MenuInputGateSignatures.h"
#include "features.h"
#include "features/common/RetainedDetour.h"
#include "memory.h"
#include "utils/DllLogger.h"
#include <stddef.h>
#include <string.h>
#include <intrin.h>
#pragma intrinsic(_ReturnAddress)

namespace MenuInputGate
{
    namespace
    {
        namespace V = Verified;
        static_assert(sizeof(void *) == 8, "UWP input gate requires x64");

        enum HookId { Queue, Dispatch, Pump, Keyboard, Motion, Policy, Smooth, CursorQuery, Count };

        struct Hook
        {
            const BYTE *signature;
            const char *mask;
            SIZE_T span;
            RetainedDetour detour;
        };

        static Hook s_Hooks[Count] = {
            {V::kQueue.bytes, V::kQueue.mask, V::kQueue.span, {}},
            {V::kDispatch.bytes, V::kDispatch.mask, V::kDispatch.span, {}},
            {V::kPump.bytes, V::kPump.mask, V::kPump.span, {}},
            {V::kKeyboard.bytes, V::kKeyboard.mask, V::kKeyboard.span, {}},
            {V::kMotion.bytes, V::kMotion.mask, V::kMotion.span, {}},
            {V::kPolicy.bytes, V::kPolicy.mask, V::kPolicy.span, {}},
            {V::kSmooth.bytes, V::kSmooth.mask, V::kSmooth.span, {}},
            {V::kGetCursor.bytes, V::kGetCursor.mask, V::kGetCursor.span, {}}
        };
        static_assert(Count == V::kHookCount, "hook signature order");
        static SRWLOCK s_Lifecycle = SRWLOCK_INIT;

        struct Addresses
        {
            uintptr_t eventManagerSlot = 0, gameSlot = 0, held = 0, transitions = 0,
                    capture = 0;
            uintptr_t keyboardVtable = 0, mouseVtable = 0, genericVtable = 0,
                    setCursor = 0, getCursor = 0, autoCursorReturn = 0;
        };

        static Addresses s_Addresses{};
        static volatile LONG s_Ready = 0, s_Requested = 0, s_Stopping = 0,
                s_InFlight = 0;
        static volatile LONG s_ForcedCursor = 0, s_ReleaseRequested = 0;
        static volatile LONG s_AutoRequested = 0, s_AutoTick = 0, s_AutoHeld = 0, s_AutoPhysical = 0;
        static volatile LONG s_AutoReset = 0; // Dispatch may signal; only the pump mutates ButtonState.
        static volatile LONG s_AutoDispatchThread = 0; // Scoped to dedicated synthetic dispatch only.
        static AutoTriggerConfig::ButtonState s_AutoButton{}; // native pump only
        static volatile LONG s_HeldKeys[256]{}, s_HeldButtons[8]{};
        static volatile LONG s_QuarantineKeys[256]{}, s_QuarantineButtons[8]{};
        static volatile LONG s_ReleaseKeys[256]{}, s_ReleaseButtons[8]{};
        // Only native game callbacks access these saved cursor values.
        static BYTE s_NativeCapture = 0;
        static bool s_NativeCursor = false;
        static uintptr_t s_ReleaseManager = 0;

        using QueueFn = void(__fastcall *)(void *, const void *, unsigned);
        using DispatchFn = uintptr_t(__fastcall *)(void *, const void *, uintptr_t,
                                                   uintptr_t);
        using PumpFn = int(__fastcall *)(void *);
        using KeyboardFn = int(__fastcall *)(void *, int, int);
        using MotionFn = void(__fastcall *)(int, int, int, int);
        using PolicyFn = void(__fastcall *)(void *);
        using SmoothFn = uintptr_t(__fastcall *)(void *, uintptr_t, uintptr_t,
                                                 uintptr_t);
        using CursorSetFn = uintptr_t(__fastcall *)(bool);
        using CursorGetFn = void *(__fastcall *)();

        static LONG Read(volatile LONG &v)
        {
            return InterlockedCompareExchange(&v, 0, 0);
        }

        template<typename T>
        static bool Load(uintptr_t p, T &out)
        {
            __try
            {
                memcpy(&out, reinterpret_cast<const void *>(p), sizeof(T));
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return false;
            }
        }

        // Signed address arithmetic used by RIP disp32 and the logical Insert slot.
        static uintptr_t AddOffset(uintptr_t base, ptrdiff_t delta)
        {
            if (delta >= 0)
            {
                const auto n = static_cast<uintptr_t>(delta);
                return n <= UINTPTR_MAX - base ? base + n : 0;
            }
            const auto n = static_cast<uintptr_t>(-(delta + 1)) + 1;
            return n <= base ? base - n : 0;
        }

        static uintptr_t ResolveAnchor(const V::Anchor &anchor)
        {
            const uintptr_t match = Memory::FindUniquePattern(
                GAME_MODULE, anchor.signature.bytes, anchor.signature.mask);
            if (!match)
                return 0;
            const auto instruction = AddOffset(match, anchor.instructionOffset);
            int32_t displacement = 0;
            if (!instruction ||
                !Load(AddOffset(instruction, anchor.displacementOffset), displacement))
                return 0;
            const auto target =
                    AddOffset(AddOffset(instruction, anchor.instructionLength), displacement);
            return target ? AddOffset(target, anchor.adjustment) : 0;
        }

        static bool Executable(uintptr_t p)
        {
            MEMORY_BASIC_INFORMATION m{};
            return p && VirtualQuery(reinterpret_cast<const void *>(p), &m, sizeof(m)) &&
                   m.State == MEM_COMMIT && !(m.Protect & (PAGE_NOACCESS | PAGE_GUARD)) &&
                   (m.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                                 PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
        }

        static bool ValidateAddresses(uintptr_t module, const Addresses &a,
                                      const uintptr_t *targets)
        {
            IMAGE_DOS_HEADER dos{};
            IMAGE_NT_HEADERS64 nt{};
            if (!Load(module, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
                dos.e_lfanew <= 0 || !Load(AddOffset(module, dos.e_lfanew), nt) ||
                nt.Signature != IMAGE_NT_SIGNATURE ||
                nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
                nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
                return false;
            const SIZE_T size = nt.OptionalHeader.SizeOfImage;
            const auto inside = [module, size](uintptr_t address, SIZE_T length)
            {
                return address >= module && length <= size &&
                       address - module <= size - length;
            };
            const uintptr_t slots[] = {a.eventManagerSlot, a.gameSlot};
            uintptr_t value = 0;
            for (auto slot: slots)
                if (!inside(slot, sizeof(uintptr_t)) || !Load(slot, value))
                    return false;
            BYTE keys[90]{}, capture = 0;
            if (!inside(a.held, sizeof(keys)) || !Load(a.held, keys) ||
                !inside(a.transitions, sizeof(keys)) || !Load(a.transitions, keys) ||
                !inside(a.capture, 1) || !Load(a.capture, capture))
                return false;
            // Cross-check against the existing dynamically resolved Insert AOB; 0x53
            // is a logical array slot, not a module offset.
            const auto insert = Memory::ResolveAddress(KEY_INSERT);
            if (!insert || AddOffset(a.held, 0x53) != insert)
                return false;
            const uintptr_t vtables[] = {
                a.keyboardVtable, a.mouseVtable,
                a.genericVtable
            };
            for (auto table: vtables)
                if (!inside(table, sizeof(uintptr_t)) || !Load(table, value) ||
                    !Executable(value))
                    return false;
            for (unsigned i = 0; i < Count; ++i)
                if (!inside(targets[i], 1) || !Executable(targets[i]))
                    return false;
            return inside(a.setCursor, 1) && Executable(a.setCursor) &&
                   inside(a.getCursor, 1) && Executable(a.getCursor) &&
                   inside(a.autoCursorReturn, 1) && Executable(a.autoCursorReturn);
        }

        static uintptr_t Manager()
        {
            uintptr_t p = 0;
            if (s_Addresses.eventManagerSlot)
                Load(s_Addresses.eventManagerSlot, p);
            return p;
        }

        static bool InputType(unsigned type)
        {
            return type <= 9 || type == 36;
        }

        // Both enqueue and dispatch use this policy. Never mutate the caller's event.
        // Physical EvKeyboard is type 0 (not 1): key+0x14, down+0x18.
        // Native input family 1, gamepad/joystick, touch, wheel and relative look are
        // dropped too. Focus/reset event 37 and all gameplay/network events pass
        // through.
        static bool Filter(const void *event, bool delivered)
        {
            unsigned type = ~0u;
            const auto p = reinterpret_cast<uintptr_t>(event);
            if (!p || !Load(p + 8, type) || !InputType(type))
                return false;
            volatile LONG *held = nullptr, *quarantine = nullptr;
            BYTE down = 0;
            unsigned key = 0;
            if (type == 0 && Load(p + 0x14, key) && key < 256 && Load(p + 0x18, down))
            {
                held = &s_HeldKeys[key];
                quarantine = &s_QuarantineKeys[key];
            } else if (type == 3 && Load(p + 0x10, key) && key < 8 &&
                       Load(p + 0x14, down))
            {
                held = &s_HeldButtons[key];
                quarantine = &s_QuarantineButtons[key];
            }
            const bool blocked = IsBlocking();
            if (quarantine)
            {
                if (blocked)
                {
                    InterlockedExchange(quarantine, down ? 1 : 0);
                    return true;
                }
                if (Read(*quarantine))
                {
                    if (!down)
                        InterlockedExchange(quarantine, 0);
                    return true; // require release before accepting another press after close
                }
                if (delivered)
                {
                    InterlockedExchange(held, down ? 1 : 0);
                    // A physical release must not cancel a still-owned automatic hold.
                    // Keep the physical snapshot truthful; synthetic events bypass Filter.
                    if (type == 3 && key == 0 && !down && Read(s_AutoHeld)) return true;
                }
            }
            return blocked;
        }

        static void CaptureHeldForRelease()
        {
            // Called only at the opening edge; include input already held before
            // injection.
            for (unsigned i = 0; i < 256; ++i)
                if (Read(s_HeldKeys[i]))
                {
                    InterlockedExchange(&s_ReleaseKeys[i], 1);
                    InterlockedExchange(&s_QuarantineKeys[i], 1);
                }
            for (unsigned i = 0; i < 90; ++i)
            {
                BYTE down = 0;
                const unsigned vk = V::kLogicalVk[i];
                if (vk && Load(s_Addresses.held + i, down) && down)
                {
                    InterlockedExchange(&s_ReleaseKeys[vk], 1);
                    InterlockedExchange(&s_QuarantineKeys[vk], 1);
                }
            }
            static constexpr unsigned slots[3] = {
                0x4D, 0x50,
                0x4C
            }; // native left/middle/right
            for (unsigned i = 0; i < 8; ++i)
            {
                BYTE down = 0;
                const bool raw = i < 3 && Load(s_Addresses.held + slots[i], down) && down;
                if (raw || Read(s_HeldButtons[i]))
                {
                    InterlockedExchange(&s_ReleaseButtons[i], 1);
                    InterlockedExchange(&s_QuarantineButtons[i], 1);
                }
            }
            InterlockedExchange(&s_ReleaseRequested, 1);
        }

        static void Put32(BYTE *e, unsigned offset, unsigned value)
        {
            memcpy(e + offset, &value, 4);
        }

        static void ReleaseOnGameThread(void *manager)
        {
            const auto dispatch =
                    reinterpret_cast<DispatchFn>(s_Hooks[Dispatch].detour.trampoline);
            alignas(8) BYTE event[32]{};
            uintptr_t vt = s_Addresses.keyboardVtable;
            memcpy(event, &vt, 8); // type 0 / down 0 / no modifiers
            for (unsigned vk = 0; vk < 256; ++vk)
                if (InterlockedExchange(&s_ReleaseKeys[vk], 0))
                {
                    Put32(event, 0x14, vk);
                    dispatch(manager, event, 0,
                             0); // deliberately bypass only our input filter
                    InterlockedExchange(&s_HeldKeys[vk], 0);
                }
            memset(event, 0, sizeof(event));
            vt = s_Addresses.mouseVtable;
            memcpy(event, &vt, 8);
            Put32(event, 8, 3);
            for (unsigned button = 0; button < 8; ++button)
                if (InterlockedExchange(&s_ReleaseButtons[button], 0))
                {
                    Put32(event, 0x10, button);
                    dispatch(manager, event, 0, 0);
                    InterlockedExchange(&s_HeldButtons[button], 0);
                }
            memset(event, 0, sizeof(event));
            vt = s_Addresses.genericVtable;
            memcpy(event, &vt, 8);
            Put32(event, 8, 37); // native focus-loss/reset input event
            dispatch(manager, event, 0, 0);
            // Native reset37 also clears the synthetic hold at downstream subscribers.
            // Rearm once in this same pump if AutoTrigger's dedicated request is fresh;
            // otherwise a menu opening/closing edge would silently lose a held request.
            s_AutoButton.owned = false;
            InterlockedExchange(&s_AutoHeld, 0);
        }

        static void __fastcall QueueHook(void *queue, const void *event,
                                         unsigned size)
        {
            InterlockedIncrement(&s_InFlight);
            __try
            {
                const uintptr_t manager = Manager();
                // This byte-buffer helper serves other objects too; only the active global
                // EventManager queue (+0x18) is eligible, and only full event headers.
                if (manager && reinterpret_cast<uintptr_t>(queue) == manager + 0x18 &&
                    size >= 16 && Filter(event, false))
                    return;
                reinterpret_cast<QueueFn>(s_Hooks[Queue].detour.trampoline)(queue, event,
                                                                            size);
            } __finally
            {
                InterlockedDecrement(&s_InFlight);
            }
        }

        static uintptr_t __fastcall DispatchHook(void *manager, const void *event,
                                                 uintptr_t r8, uintptr_t r9)
        {
            InterlockedIncrement(&s_InFlight);
            __try
            {
                const bool local = reinterpret_cast<uintptr_t>(manager) == Manager();
                if (local && Filter(event, true))
                    return 0;
                unsigned type = 0;
                const bool reset = local && event &&
                                   Load(reinterpret_cast<uintptr_t>(event) + 8, type) && type == 37;
                const uintptr_t result =
                        reinterpret_cast<DispatchFn>(s_Hooks[Dispatch].detour.trampoline)(
                            manager, event, r8, r9);
                if (reset && reinterpret_cast<uintptr_t>(manager) == Manager())
                {
                    // Native focus/reset clears downstream button state. Signal a
                    // re-arm, not a cancelled target request; never mutate pump state here.
                    InterlockedExchange(&s_AutoReset, 1);
                    InterlockedExchange(&s_HeldButtons[0], 0);
                    InterlockedExchange(&s_AutoPhysical, 0);
                }
                return result;
            } __finally
            {
                InterlockedDecrement(&s_InFlight);
            }
        }

        static void * __fastcall CursorQueryHook()
        {
            InterlockedIncrement(&s_InFlight);
            __try
            {
                // HUD's left/down consumer rejects fire while CoreCursor is visible.
                // Exempt ONLY our synchronous synthetic event at that verified call.
                // Do not change the real cursor, capture byte, physical filter, or
                // other HUD/UI/Policy queries. A null cursor owns no COM reference.
                if (Read(s_AutoDispatchThread) != 0 &&
                    static_cast<DWORD>(Read(s_AutoDispatchThread)) == GetCurrentThreadId() &&
                    reinterpret_cast<uintptr_t>(_ReturnAddress()) == s_Addresses.autoCursorReturn)
                    return nullptr;
                return reinterpret_cast<CursorGetFn>(s_Hooks[CursorQuery].detour.trampoline)();
            } __finally
            {
                InterlockedDecrement(&s_InFlight);
            }
        }

        static void ServiceAutoFire(void *manager)
        {
            if (InterlockedExchange(&s_AutoReset, 0))
            {
                s_AutoButton.owned = false;
                InterlockedExchange(&s_AutoHeld, 0);
            }
            const DWORD tick = static_cast<DWORD>(Read(s_AutoTick));
            const bool requested = Read(s_AutoRequested) &&
                                   static_cast<DWORD>(GetTickCount() - tick) <= 250;
            // Focus/menu govern PHYSICAL input, not this dedicated target-driven source.
            // Preserve the normal Filter/QueueHook/DispatchHook policy for real events.
            const bool blocked = !Ready();
            const bool physicalAllowed = !IsBlocking() &&
                                         (!NativeMenuInput::Ready() || NativeMenuInput::GameFocused());
            const bool physical = physicalAllowed &&
                                  (Read(s_HeldButtons[0]) ||
                                   (Read(s_AutoPhysical) && static_cast<DWORD>(GetTickCount() - tick) <= 250));
            const auto action = s_AutoButton.Update(requested, physical, blocked);
            if (action == AutoTriggerConfig::ButtonAction::None)
            {
                InterlockedExchange(&s_AutoHeld, s_AutoButton.owned ? 1 : 0);
                return;
            }
            alignas(8) BYTE event[32]{};
            const uintptr_t vt = s_Addresses.mouseVtable;
            memcpy(event, &vt, sizeof(vt));
            Put32(event, 8, 3); // EvMouseButton
            Put32(event, 0x10, 0); // left button
            event[0x14] = action == AutoTriggerConfig::ButtonAction::Down ? 1 : 0;
            // Mark ownership before dispatch; a partial fault still requires mouse-up.
            InterlockedExchange(&s_AutoHeld, 1);
            __try
            {
                const LONG previous = InterlockedExchange(
                    &s_AutoDispatchThread, static_cast<LONG>(GetCurrentThreadId()));
                __try
                {
                    reinterpret_cast<DispatchFn>(s_Hooks[Dispatch].detour.trampoline)(manager, event, 0, 0);
                } __finally
                {
                    // Also clear the exception scope after a partial native fault.
                    InterlockedExchange(&s_AutoDispatchThread, previous);
                }
                InterlockedExchange(&s_AutoHeld, s_AutoButton.owned ? 1 : 0);
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
                s_AutoButton.owned = true;
                InterlockedExchange(&s_AutoRequested, 0);
            }
        }

        static int __fastcall PumpHook(void *manager)
        {
            InterlockedIncrement(&s_InFlight);
            __try
            {
                if (reinterpret_cast<uintptr_t>(manager) == Manager())
                {
                    const bool blocked = IsBlocking();
                    if (InterlockedExchange(&s_ReleaseRequested, 0) ||
                        (blocked &&
                         s_ReleaseManager != reinterpret_cast<uintptr_t>(manager)))
                    {
                        ReleaseOnGameThread(manager);
                        s_ReleaseManager = reinterpret_cast<uintptr_t>(manager);
                    }
                    if (!blocked)
                        s_ReleaseManager = 0;
                }
                // Consume subscription changes and queued focus/reset events FIRST.
                // A synthetic down submitted before the original pump could be erased
                // by a later reset in that same queue while its ownership stayed true.
                const int result =
                        reinterpret_cast<PumpFn>(s_Hooks[Pump].detour.trampoline)(manager);
                if (reinterpret_cast<uintptr_t>(manager) == Manager())
                    ServiceAutoFire(manager);
                return result;
            } __finally
            {
                InterlockedDecrement(&s_InFlight);
            }
        }

        static int SampleKeyboardOnly(int physical, int logical)
        {
            if (logical < 0 || logical >= 90 || physical < 0 || physical >= 256)
                return 0;
            uintptr_t game = 0, input = 0, devices = 0;
            uint16_t word = 0;
            BYTE was = 0;
            // Verified native helpers: Game::input at +0x20; keyboard bank at
            // input+0x28; device is bank+0x18; primitive[physical] starts at +0x78.
            const bool down =
                    Load(s_Addresses.gameSlot, game) && game && Load(game + 0x20, input) &&
                    input && Load(input + 0x28, devices) && devices &&
                    Load(devices + 0x18 + 0x78 + 4u * static_cast<unsigned>(physical),
                         word) &&
                    (word & 0x8000u);
            const auto held = s_Addresses.held + static_cast<unsigned>(logical);
            const auto edge = s_Addresses.transitions + static_cast<unsigned>(logical);
            __try
            {
                was = *reinterpret_cast<const BYTE *>(held);
                *reinterpret_cast<BYTE *>(held) = down ? 1 : 0;
                *reinterpret_cast<BYTE *>(edge) = (!down && was) ? 1 : 0;
            } __except (EXCEPTION_EXECUTE_HANDLER)
            {
                return 0;
            }
            return down ? 1 : 0;
        }

        static int __fastcall KeyboardHook(void *context, int physical, int logical)
        {
            InterlockedIncrement(&s_InFlight);
            __try
            {
                // Existing native input tick services UI-affine bridge teardown. Its own
                // thread-id guard keeps COM event removal off foreign game threads.
                NativeMenuInput::ServiceShutdownOnUiThread();
                const unsigned vk =
                        (logical >= 0 && logical < 90) ? V::kLogicalVk[logical] : 0;
                int result = 0;
                if (IsBlocking() || (vk && Read(s_QuarantineKeys[vk])))
                    result = SampleKeyboardOnly(physical, logical);
                else
                    result = reinterpret_cast<KeyboardFn>(s_Hooks[Keyboard].detour.trampoline)(
                        context, physical, logical);
                if (logical == 0x53)
                {
                    BYTE down = 0;
                    if (Load(s_Addresses.held + 0x53, down)) NativeMenuInput::ObserveGameInsert(down != 0);
                }
                return result;
            } __finally
            {
                InterlockedDecrement(&s_InFlight);
            }
        }

        static void __fastcall MotionHook(int kind, int x, int y, int pointerId)
        {
            InterlockedIncrement(&s_InFlight);
            __try
            {
                if (!IsBlocking())
                    reinterpret_cast<MotionFn>(s_Hooks[Motion].detour.trampoline)(kind, x, y,
                        pointerId);
                // NativeMenuInput observes CoreWindow before gameplay consumption;
                // no GLF-event or OS-coordinate fallback supplies ImGui input.
            } __finally
            {
                InterlockedDecrement(&s_InFlight);
            }
        }

        static bool CurrentCursorVisible()
        {
            void *cursor = reinterpret_cast<CursorGetFn>(s_Addresses.getCursor)();
            if (!cursor)
                return false;
            using ReleaseFn = unsigned long(__fastcall *)(void *);
            reinterpret_cast<ReleaseFn>((*static_cast<void ***>(cursor))[2])(cursor);
            return true;
        }

        static void RestoreCursor()
        {
            if (!Read(s_ForcedCursor))
                return;
            *reinterpret_cast<BYTE *>(s_Addresses.capture) = s_NativeCapture;
            reinterpret_cast<CursorSetFn>(s_Addresses.setCursor)(s_NativeCursor);
            InterlockedExchange(&s_ForcedCursor, 0);
        }

        static void __fastcall PolicyHook(void *game)
        {
            InterlockedIncrement(&s_InFlight);
            __try
            {
                // Reconstitute the last native state before asking native policy to
                // evaluate the CURRENT menu/death/level/focus state; never skip its whole
                // frame logic.
                RestoreCursor();
                reinterpret_cast<PolicyFn>(s_Hooks[Policy].detour.trampoline)(game);
                if (IsBlocking())
                {
                    s_NativeCapture = *reinterpret_cast<const BYTE *>(s_Addresses.capture);
                    s_NativeCursor = CurrentCursorVisible();
                    // Set pending before calling COM so shutdown also waits after a partial
                    // fault.
                    InterlockedExchange(&s_ForcedCursor, 1);
                    *reinterpret_cast<BYTE *>(s_Addresses.capture) = 0;
                    reinterpret_cast<CursorSetFn>(s_Addresses.setCursor)(true);
                }
            } __finally
            {
                InterlockedDecrement(&s_InFlight);
            }
        }

        static uintptr_t __fastcall SmoothHook(void *control, uintptr_t rdx,
                                               uintptr_t r8, uintptr_t r9)
        {
            InterlockedIncrement(&s_InFlight);
            __try
            {
                if (IsBlocking())
                {
                    auto *p = static_cast<BYTE *>(control);
                    // Exact reset fields from PlayerControl type37; keep sensitivity/object
                    // pointers (+0x10/+0x14/+0xC8) and component lifecycle untouched.
                    memset(p + 0x08, 0, 8);
                    memset(p + 0x18, 0, 0x2C);
                    memset(p + 0x48, 0, 0x40);
                    p[0xC4] = 0;
                }
                return reinterpret_cast<SmoothFn>(s_Hooks[Smooth].detour.trampoline)(
                    control, rdx, r8, r9);
            } __finally
            {
                InterlockedDecrement(&s_InFlight);
            }
        }

        static void *Destination(unsigned id)
        {
            switch (id)
            {
                case Queue:
                    return reinterpret_cast<void *>(&QueueHook);
                case Dispatch:
                    return reinterpret_cast<void *>(&DispatchHook);
                case Pump:
                    return reinterpret_cast<void *>(&PumpHook);
                case Keyboard:
                    return reinterpret_cast<void *>(&KeyboardHook);
                case Motion:
                    return reinterpret_cast<void *>(&MotionHook);
                case Policy:
                    return reinterpret_cast<void *>(&PolicyHook);
                case Smooth:
                    return reinterpret_cast<void *>(&SmoothHook);
                default:
                    return reinterpret_cast<void *>(&CursorQueryHook);
            }
        }

        static bool DisableAll()
        {
            bool ok = true;
            for (unsigned i = Count; i > 0; --i)
                if (!RetainedDetourDisable(&s_Hooks[i - 1].detour))
                    ok = false;
            return ok;
        }
    } // namespace

    bool Ready()
    {
        return Read(s_Ready) != 0 && !Read(s_Stopping);
    }

    void SetAutoFireHeld(bool held, bool physicalHeld)
    {
        InterlockedExchange(&s_AutoPhysical, physicalHeld ? 1 : 0);
        InterlockedExchange(&s_AutoTick, static_cast<LONG>(GetTickCount()));
        InterlockedExchange(&s_AutoRequested, held && Ready() ? 1 : 0);
    }

    bool AutoFireHeld()
    {
        return Read(s_AutoHeld) != 0;
    }

    bool AutoFirePending()
    {
        return Read(s_AutoRequested) || Read(s_AutoHeld);
    }

    bool IsBlocking()
    {
        return Ready() && Read(s_Requested) != 0;
    }

    void SetMenuVisible(bool visible)
    {
        const bool next = visible && Ready();
        const bool old = Read(s_Requested) != 0;
        if (next && !old)
        {
            InterlockedExchange(&s_Requested,
                                1); // suppress before collecting the held snapshot
            CaptureHeldForRelease();
        } else if (!next)
        {
            if (old)
                CaptureHeldForRelease(); // quarantine the closing click/Insert until
            // release
            InterlockedExchange(&s_Requested, 0);
        }
    }

    bool Initialize()
    {
        AcquireSRWLockExclusive(&s_Lifecycle);
        if (Read(s_Ready))
        {
            ReleaseSRWLockExclusive(&s_Lifecycle);
            return true;
        }
        const uintptr_t module = Memory::GetModuleBase(GAME_MODULE);
        bool ok = module != 0;
        uintptr_t targets[Count]{};
        for (unsigned i = 0; ok && i < Count; ++i)
        {
            targets[i] = Memory::FindUniquePattern(GAME_MODULE, s_Hooks[i].signature,
                                                   s_Hooks[i].mask);
            ok = targets[i] != 0;
        }
        // Each dependency has its OWN unique wildcard AOB. Global/vtable addresses
        // are decoded from signed RIP operands at the matched instruction, never
        // recovered through a fixed module RVA or a previous-build fallback.
        Addresses resolved{};
        if (ok)
        {
            resolved.eventManagerSlot = ResolveAnchor(V::kEventManager);
            resolved.gameSlot = ResolveAnchor(V::kGame);
            resolved.held = ResolveAnchor(V::kHeld);
            resolved.transitions = ResolveAnchor(V::kTransitions);
            resolved.capture = ResolveAnchor(V::kCapture);
            resolved.keyboardVtable = ResolveAnchor(V::kKeyboardVtable);
            resolved.mouseVtable = ResolveAnchor(V::kMouseVtable);
            resolved.genericVtable = ResolveAnchor(V::kGenericVtable);
            resolved.setCursor = Memory::FindUniquePattern(
                GAME_MODULE, V::kSetCursor.bytes, V::kSetCursor.mask);
            resolved.getCursor = targets[CursorQuery];
            const uintptr_t cursorCall = Memory::FindUniquePattern(
                GAME_MODULE, V::kAutoFireCursorCall.bytes, V::kAutoFireCursorCall.mask);
            int32_t cursorDisplacement = 0;
            if (cursorCall &&
                Load(cursorCall + V::kAutoFireCursorCallOffset + 1, cursorDisplacement))
            {
                const uintptr_t returnSite = cursorCall + V::kAutoFireCursorReturnOffset;
                // The unique HUD anchor must call the same resolved native getter.
                if (AddOffset(returnSite, cursorDisplacement) == resolved.getCursor)
                    resolved.autoCursorReturn = returnSite;
            }
            ok = ValidateAddresses(module, resolved, targets);
        }
        if (ok)
            s_Addresses =
                    resolved; // publish all dependencies before enabling any callback
        if (ok)
        {
            InterlockedExchange(&s_Stopping, 0);
            for (unsigned i = 0; i < Count; ++i)
                if (!RetainedDetourEnable(&s_Hooks[i].detour, targets[i], Destination(i),
                                          s_Hooks[i].span))
                {
                    ok = false;
                    break;
                }
        }
        if (ok)
        {
            InterlockedExchange(&s_Ready, 1);
            DllLogger::Log("INPUT:GATE",
                           "8 native input boundaries installed; synthetic HUD cursor gate isolated");
        } else
        {
            InterlockedExchange(&s_Requested, 0);
            DisableAll();
            DllLogger::Log("INPUT:GATE",
                           "signature/install failed; overlay opening withheld");
        }
        ReleaseSRWLockExclusive(&s_Lifecycle);
        return ok;
    }

    bool TryShutdown()
    {
        SetAutoFireHeld(false);
        InterlockedExchange(&s_Stopping, 1);
        SetMenuVisible(false);
        const ULONGLONG deadline = GetTickCount64() + 1500;
        // The game thread owns COM/cursor restoration. Never restore it on unload
        // thread.
        while (Read(s_ForcedCursor) || Read(s_InFlight) || Read(s_AutoHeld))
        {
            if (GetTickCount64() >= deadline)
            {
                SetLastError(ERROR_IO_INCOMPLETE);
                return false;
            }
            Sleep(1);
        }
        AcquireSRWLockExclusive(&s_Lifecycle);
        const bool disabled = DisableAll();
        if (disabled)
            InterlockedExchange(&s_Ready, 0);
        ReleaseSRWLockExclusive(&s_Lifecycle);
        if (!disabled)
            return false;
        while (Read(s_InFlight))
        {
            if (GetTickCount64() >= deadline)
            {
                SetLastError(ERROR_IO_INCOMPLETE);
                return false;
            }
            Sleep(1);
        }
        return true;
    }
} // namespace MenuInputGate
