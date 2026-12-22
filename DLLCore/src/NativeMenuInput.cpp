#include "NativeMenuInput.h"
#include "NativeMenuInputBootstrap.h"
#include "features/common/RetainedDetour.h"
#include "memory.h"
#include "features.h"
#include "MenuInputGate.h"
#include "menu.h"
#include "shared.h"
#include "../../Shared/SharedInput.h"
#include "../../Shared/KeyNames.h"
#include "utils/DllLogger.h"
#include "imgui.h"
#include <windows.h>
#include <roapi.h>
#include <asyncinfo.h>

#include <windows.ui.core.h>
#include <windows.ui.input.h>
#include <windows.ui.text.core.h>
#include <CoreWindow.h>
#include <wrl.h>
#include <wrl/wrappers/corewrappers.h>
#include <float.h>
#include <stdio.h>
#include <string.h>

namespace NativeMenuInput
{
    namespace
    {
        namespace Core = ABI::Windows::UI::Core;

        namespace Foundation = ABI::Windows::Foundation;
        namespace Input = ABI::Windows::UI::Input;
        namespace Text = ABI::Windows::UI::Text::Core;
        using Microsoft::WRL::ComPtr;
        using Microsoft::WRL::Callback;
        using Microsoft::WRL::Wrappers::HStringReference;
        template<class Args>
        using Handler = Foundation::ITypedEventHandler<Core::CoreWindow *, Args *>;

        enum class Kind { Key, Pointer, Wheel, Text, Focus, MouseReset };

        struct Event
        {
            Kind kind{};
            unsigned code = 0, flags = 0, buttons = 0;
            float x = 0, y = 0;
            DWORD tick = 0;
        };

        struct Snapshot
        {
            bool keys[256]{};
            unsigned buttons = 0;
            float x = 0, y = 0;
            bool position = false, focused = false;
        };

        constexpr unsigned kCapacity = 1024;
        static SRWLOCK s_QueueLock = SRWLOCK_INIT, s_ControlLock = SRWLOCK_INIT;
        static Event s_Queue[kCapacity]{};
        static unsigned s_Count = 0;
        static bool s_Overflow = false;
        static Snapshot s_Raw{};
        static volatile LONG s_Started = 0, s_Ready = 0, s_Stop = 0, s_Pending = 0;
        static volatile LONG s_Attaching = 0, s_LastAttempt = 0, s_Armed = 0;
        static volatile LONG s_InsertSampled = 0, s_InsertDown = 0, s_InsertEdges = 0;
        static RetainedDetour s_PointerBootstrap{}, s_RelativeBootstrap{};

        struct Diagnostic
        {
            const char *stage;
            HRESULT result;
            unsigned sequence;
        };

        static Diagnostic s_Diagnostic{"waiting for native UI callback", E_PENDING, 0};

        static void Diagnose(const char *stage, HRESULT result)
        {
            AcquireSRWLockExclusive(&s_QueueLock);
            s_Diagnostic.stage = stage;
            s_Diagnostic.result = result;
            ++s_Diagnostic.sequence;
            ReleaseSRWLockExclusive(&s_QueueLock);
        }

        static void ReportDiagnostic()
        {
            static unsigned reported = 0;
            AcquireSRWLockExclusive(&s_QueueLock);
            const Diagnostic d = s_Diagnostic;
            ReleaseSRWLockExclusive(&s_QueueLock);
            if (d.sequence != reported)
            {
                reported = d.sequence;
                DllLogger::Log("INPUT:NATIVE", d.stage);
                DllLogger::LogAddr("INPUT:NATIVE", "HRESULT=0x", static_cast<unsigned long>(d.result), "");
            }
        }

        static volatile LONG s_DelegateOwners = 0, s_InFlight = 0, s_Tokens = 0;
        static volatile LONG s_UiThreadId = 0, s_RemoveRuns = 0, s_ActionStatus = -1;
        static ComPtr<Core::ICoreDispatcher> s_Dispatcher;
        static ComPtr<Foundation::IAsyncAction> s_Action;
        static ComPtr<Text::ICoreTextEditContext> s_EditContext;
        // Accessed only on the UI dispatcher. No native event callback touches ImGui
        // or shared mappings. All handler references must die before image teardown.
        static ComPtr<Core::ICoreWindow> s_Window;
        static ComPtr<Core::ICoreAcceleratorKeys> s_Accelerators;

        enum TokenId
        {
            KeyDown, KeyUp, Character, Moved, Pressed, Released, Wheel, Lost, Exited, Activated, Accelerator,
            TextRequested, SelectionRequested, TextUpdating, SelectionUpdating, FormatUpdating, LayoutRequested,
            CompositionStarted, CompositionCompleted, TextFocusRemoved, TokenCount
        };

        static EventRegistrationToken s_Token[TokenCount]{};

        static LONG Read(volatile LONG &v)
        {
            return InterlockedCompareExchange(&v, 0, 0);
        }

        struct Lifetime
        {
            Lifetime()
            {
                InterlockedIncrement(&s_DelegateOwners);
            }

            Lifetime(const Lifetime &)
            {
                InterlockedIncrement(&s_DelegateOwners);
            }

            ~Lifetime()
            {
                InterlockedDecrement(&s_DelegateOwners);
            }
        };

        struct Flight
        {
            Flight()
            {
                InterlockedIncrement(&s_InFlight);
            }

            ~Flight()
            {
                InterlockedDecrement(&s_InFlight);
            }
        };


        constexpr int kTextCapacity = 2048; // 1024 ASCII bytes plus terminator fit without truncating IME state
        constexpr LONG kTextTokens = ((1L << TokenCount) - 1) & ~((1L << TextRequested) - 1);
        struct TextStore
        {
            wchar_t text[kTextCapacity]{};
            int length = 0, maxBytes = 513;
            Text::CoreTextRange selection{};
            uint64_t revision = 0, applied = 0;
            bool wanted = false, textDirty = false, selectionDirty = false, layoutDirty = false;
            float left = 0, top = 0, right = 1, bottom = 1;
            float caretX = 0, caretY = 0, lineHeight = 0.03f;
        };
        static SRWLOCK s_TextLock = SRWLOCK_INIT;
        static TextStore s_Text{};
        static volatile LONG s_TextUiFocused = 0, s_Composing = 0;
        static volatile LONG s_TextServicing = 0;
        static volatile LONG64 s_CompositionEnded = 0;
        static int s_NotifiedLength = 0; // UI-thread only
        static bool s_TextRegistered = false; // UI-thread only
        static ULONGLONG s_TextLastAttempt = 0;
        static void (*s_PreviousIme)(ImGuiContext *, ImGuiViewport *, ImGuiPlatformImeData *) = nullptr;
        static bool s_ImeInstalled = false; // Present, then drained teardown

        static bool TextBoundary(const wchar_t *text, int length, int at)
        {
            return at >= 0 && at <= length &&
                !(at > 0 && at < length && text[at] >= 0xdc00 && text[at] <= 0xdfff &&
                  text[at - 1] >= 0xd800 && text[at - 1] <= 0xdbff);
        }
        static bool TextRangeValid(const wchar_t *text, int length, Text::CoreTextRange r)
        {
            return r.StartCaretPosition <= r.EndCaretPosition &&
                TextBoundary(text, length, r.StartCaretPosition) && TextBoundary(text, length, r.EndCaretPosition);
        }
        // Called by CoreText on the owning UI thread. Accept whole updates atomically:
        // no partial UTF-8 truncation, no surrogate splitting, no lost intermediate preedit.
        static bool ApplyTextUpdate(Text::CoreTextRange range, const wchar_t *value, unsigned count,
                                    Text::CoreTextRange selection)
        {
            bool ok = false;
            AcquireSRWLockExclusive(&s_TextLock);
            if (s_Text.wanted && count < kTextCapacity &&
                TextRangeValid(s_Text.text, s_Text.length, range))
            {
                const int length = s_Text.length - (range.EndCaretPosition - range.StartCaretPosition) +
                    static_cast<int>(count);
                if (length < kTextCapacity)
                {
                    wchar_t next[kTextCapacity]{};
                    memcpy(next, s_Text.text, range.StartCaretPosition * sizeof(wchar_t));
                    if (count) memcpy(next + range.StartCaretPosition, value, count * sizeof(wchar_t));
                    memcpy(next + range.StartCaretPosition + count, s_Text.text + range.EndCaretPosition,
                        (s_Text.length - range.EndCaretPosition) * sizeof(wchar_t));
                    const int bytes = length ? WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
                        next, length, nullptr, 0, nullptr, nullptr) : 0;
                    bool singleLine = true;
                    for (int i = 0; i < length; ++i) if (next[i] < 0x20 || next[i] == 0x7f) singleLine = false;
                    if (singleLine && (!length || bytes > 0) && bytes < s_Text.maxBytes &&
                        TextRangeValid(next, length, selection))
                    {
                        memcpy(s_Text.text, next, (length + 1) * sizeof(wchar_t));
                        s_Text.length = length;
                        s_Text.selection = selection;
                        s_Text.textDirty = s_Text.selectionDirty = false;
                        ++s_Text.revision;
                        s_NotifiedLength = length;
                        ok = true;
                    }
                }
            }
            ReleaseSRWLockExclusive(&s_TextLock);
            return ok;
        }
        static HRESULT OnTextUpdating(Text::ICoreTextTextUpdatingEventArgs *args)
        {
            Flight flight;
            if (!args || Read(s_Stop)) return S_OK;
            Text::CoreTextRange range{}, selection{};
            HSTRING text = nullptr;
            HRESULT hr = args->get_Range(&range);
            if (SUCCEEDED(hr)) hr = args->get_NewSelection(&selection);
            if (SUCCEEDED(hr)) hr = args->get_Text(&text);
            UINT32 length = 0;
            const wchar_t *value = WindowsGetStringRawBuffer(text, &length);
            const bool ok = SUCCEEDED(hr) && ApplyTextUpdate(range, value, length, selection);
            WindowsDeleteString(text);
            return args->put_Result(ok ? Text::CoreTextTextUpdatingResult_Succeeded :
                Text::CoreTextTextUpdatingResult_Failed);
        }
        static HRESULT OnTextRequested(Text::ICoreTextTextRequestedEventArgs *args)
        {
            Flight flight;
            if (!args || Read(s_Stop)) return S_OK;
            ComPtr<Text::ICoreTextTextRequest> request;
            Text::CoreTextRange range{};
            HRESULT hr = args->get_Request(&request);
            if (SUCCEEDED(hr)) hr = request->get_Range(&range);
            if (FAILED(hr)) return hr;
            HSTRING text = nullptr;
            AcquireSRWLockShared(&s_TextLock);
            const int start = range.StartCaretPosition < 0 ? 0 :
                (range.StartCaretPosition > s_Text.length ? s_Text.length : range.StartCaretPosition);
            const int end = range.EndCaretPosition < start ? start :
                (range.EndCaretPosition > s_Text.length ? s_Text.length : range.EndCaretPosition);
            hr = WindowsCreateString(s_Text.text + start, end - start, &text);
            ReleaseSRWLockShared(&s_TextLock);
            if (SUCCEEDED(hr)) hr = request->put_Text(text);
            WindowsDeleteString(text);
            return hr;
        }
        static HRESULT OnSelectionRequested(Text::ICoreTextSelectionRequestedEventArgs *args)
        {
            Flight flight;
            if (!args || Read(s_Stop)) return S_OK;
            ComPtr<Text::ICoreTextSelectionRequest> request;
            HRESULT hr = args->get_Request(&request);
            if (FAILED(hr)) return hr;
            AcquireSRWLockShared(&s_TextLock);
            const Text::CoreTextRange selection = s_Text.selection;
            ReleaseSRWLockShared(&s_TextLock);
            return request->put_Selection(selection);
        }
        static HRESULT OnSelectionUpdating(Text::ICoreTextSelectionUpdatingEventArgs *args)
        {
            Flight flight;
            if (!args || Read(s_Stop)) return S_OK;
            Text::CoreTextRange range{};
            const HRESULT hr = args->get_Selection(&range);
            AcquireSRWLockExclusive(&s_TextLock);
            const bool ok = SUCCEEDED(hr) && s_Text.wanted && TextRangeValid(s_Text.text, s_Text.length, range);
            if (ok) { s_Text.selection = range; s_Text.selectionDirty = false; ++s_Text.revision; }
            ReleaseSRWLockExclusive(&s_TextLock);
            return args->put_Result(ok ? Text::CoreTextSelectionUpdatingResult_Succeeded :
                Text::CoreTextSelectionUpdatingResult_Failed);
        }
        static HRESULT OnTextLayout(Text::ICoreTextLayoutRequestedEventArgs *args)
        {
            Flight flight;
            if (!args || Read(s_Stop) || !s_Window) return S_OK;
            ComPtr<Text::ICoreTextLayoutRequest> request;
            ComPtr<Text::ICoreTextLayoutBounds> bounds;
            ComPtr<ICoreWindowInterop> interop;
            HWND hwnd = nullptr;
            HRESULT hr = args->get_Request(&request);
            if (SUCCEEDED(hr)) hr = request->get_LayoutBounds(&bounds);
            if (SUCCEEDED(hr)) hr = s_Window.As(&interop);
            if (SUCCEEDED(hr)) hr = interop->get_WindowHandle(&hwnd);
            if (FAILED(hr)) return hr;
            RECT client{}; POINT origin{};
            if (!GetClientRect(hwnd, &client) || !ClientToScreen(hwnd, &origin)) return HRESULT_FROM_WIN32(GetLastError());
            AcquireSRWLockShared(&s_TextLock);
            const float width = static_cast<float>(client.right), height = static_cast<float>(client.bottom);
            Foundation::Rect control{origin.x + s_Text.left * width, origin.y + s_Text.top * height,
                (s_Text.right - s_Text.left) * width, (s_Text.bottom - s_Text.top) * height};
            Foundation::Rect caret{origin.x + s_Text.caretX * width, origin.y + s_Text.caretY * height,
                2.0f, s_Text.lineHeight * height};
            ReleaseSRWLockShared(&s_TextLock);
            if (control.Width < 1) control.Width = 1;
            if (control.Height < 1) control.Height = 1;
            if (caret.Height < 1) caret.Height = 1; // zero bounds hide IME candidate windows
            hr = bounds->put_ControlBounds(control);
            return SUCCEEDED(hr) ? bounds->put_TextBounds(caret) : hr;
        }
        static bool RemoveTextOnUiThread(bool restarting = false)
        {
            if (Read(s_TextServicing) && !restarting) return false; // never release a reentrant COM call
            s_TextRegistered = false;
            if (!s_EditContext) return !(Read(s_Tokens) & kTextTokens);
            if (Read(s_TextUiFocused))
            {
                const HRESULT hr = s_EditContext->NotifyFocusLeave();
                if (FAILED(hr)) Diagnose("CoreText NotifyFocusLeave failed", hr);
            }
            InterlockedExchange(&s_TextUiFocused, 0);
            InterlockedExchange(&s_Composing, 0);
            bool ok = true;
#define REMOVE_TEXT(ID, NAME) do { if(Read(s_Tokens)&(1L<<ID)) { \
  const HRESULT removed=s_EditContext->remove_##NAME(s_Token[ID]); \
  if(SUCCEEDED(removed)) InterlockedAnd(&s_Tokens,~(1L<<ID)); \
  else { ok=false; Diagnose("CoreText remove_" #NAME " failed",removed); } } } while(false)
            REMOVE_TEXT(TextRequested, TextRequested);
            REMOVE_TEXT(SelectionRequested, SelectionRequested);
            REMOVE_TEXT(TextUpdating, TextUpdating);
            REMOVE_TEXT(SelectionUpdating, SelectionUpdating);
            REMOVE_TEXT(FormatUpdating, FormatUpdating);
            REMOVE_TEXT(LayoutRequested, LayoutRequested);
            REMOVE_TEXT(CompositionStarted, CompositionStarted);
            REMOVE_TEXT(CompositionCompleted, CompositionCompleted);
            REMOVE_TEXT(TextFocusRemoved, FocusRemoved);
#undef REMOVE_TEXT
            if (!(Read(s_Tokens) & kTextTokens)) s_EditContext.Reset();
            return ok;
        }
        static HRESULT RegisterTextOnUiThread()
        {
            ComPtr<Text::ICoreTextServicesManagerStatics> factory;
            ComPtr<Text::ICoreTextServicesManager> manager;
            HRESULT hr = RoGetActivationFactory(HStringReference(
                RuntimeClass_Windows_UI_Text_Core_CoreTextServicesManager).Get(), IID_PPV_ARGS(&factory));
            if (SUCCEEDED(hr)) hr = factory->GetForCurrentView(&manager);
            if (SUCCEEDED(hr)) hr = manager->CreateEditContext(&s_EditContext);
            if (FAILED(hr)) return hr;
            hr = s_EditContext->put_InputScope(Text::CoreTextInputScope_Text);
            if (SUCCEEDED(hr)) hr = s_EditContext->put_InputPaneDisplayPolicy(Text::CoreTextInputPaneDisplayPolicy_Manual);
            if (FAILED(hr)) return hr;
#define ADD_TEXT(ID, NAME, ARGS, BODY) do { \
  auto handler=Callback<Foundation::ITypedEventHandler<Text::CoreTextEditContext *,Text::ARGS *>> \
    ([life=Lifetime{}](Text::ICoreTextEditContext *,Text::I##ARGS *args)->HRESULT BODY); \
  hr=handler?s_EditContext->add_##NAME(handler.Get(),&s_Token[ID]):E_OUTOFMEMORY; \
  if(FAILED(hr)) return hr; InterlockedOr(&s_Tokens,1L<<ID); } while(false)
            ADD_TEXT(TextRequested, TextRequested, CoreTextTextRequestedEventArgs, { return OnTextRequested(args); });
            ADD_TEXT(SelectionRequested, SelectionRequested, CoreTextSelectionRequestedEventArgs, { return OnSelectionRequested(args); });
            ADD_TEXT(TextUpdating, TextUpdating, CoreTextTextUpdatingEventArgs, { return OnTextUpdating(args); });
            ADD_TEXT(SelectionUpdating, SelectionUpdating, CoreTextSelectionUpdatingEventArgs, { return OnSelectionUpdating(args); });
            ADD_TEXT(LayoutRequested, LayoutRequested, CoreTextLayoutRequestedEventArgs, { return OnTextLayout(args); });
            ADD_TEXT(FormatUpdating, FormatUpdating, CoreTextFormatUpdatingEventArgs, {
                Flight flight; return args->put_Result(Text::CoreTextFormatUpdatingResult_Succeeded);
            });
            ADD_TEXT(CompositionStarted, CompositionStarted, CoreTextCompositionStartedEventArgs, {
                Flight flight; if (!Read(s_Stop)) InterlockedExchange(&s_Composing, 1); return S_OK;
            });
            ADD_TEXT(CompositionCompleted, CompositionCompleted, CoreTextCompositionCompletedEventArgs, {
                Flight flight; InterlockedExchange(&s_Composing, 0);
                InterlockedExchange64(&s_CompositionEnded, static_cast<LONG64>(GetTickCount64())); return S_OK;
            });
#undef ADD_TEXT
            auto removed = Callback<Foundation::ITypedEventHandler<Text::CoreTextEditContext *, IInspectable *>>(
                [life=Lifetime{}](Text::ICoreTextEditContext *, IInspectable *)->HRESULT {
                    Flight flight; InterlockedExchange(&s_TextUiFocused, 0);
                    InterlockedExchange(&s_Composing, 0); return S_OK;
                });
            hr = removed ? s_EditContext->add_FocusRemoved(removed.Get(), &s_Token[TextFocusRemoved]) : E_OUTOFMEMORY;
            if (SUCCEEDED(hr))
            {
                InterlockedOr(&s_Tokens, 1L << TextFocusRemoved);
                s_TextRegistered = true;
            }
            return hr;
        }
        static void ServiceTextOnUiThread()
        {
            if (Read(s_Stop) ||
                static_cast<DWORD>(Read(s_UiThreadId)) != GetCurrentThreadId()) return;
            if (InterlockedCompareExchange(&s_TextServicing, 1, 0)) return;
            Flight flight;
            struct FinishTextService { ~FinishTextService() { InterlockedExchange(&s_TextServicing, 0); } } finish;
            if (!s_TextRegistered)
            {
                AcquireSRWLockShared(&s_TextLock);
                const bool requested = s_Text.wanted;
                ReleaseSRWLockShared(&s_TextLock);
                const ULONGLONG now = GetTickCount64();
                if (!requested || (s_TextLastAttempt && now - s_TextLastAttempt < 5000)) return;
                s_TextLastAttempt = now;
                if (!RemoveTextOnUiThread(true)) return;
                const HRESULT created = RegisterTextOnUiThread();
                if (FAILED(created))
                {
                    Diagnose("CoreText initialization retry failed", created);
                    RemoveTextOnUiThread(true);
                    return;
                }
            }
            AcquireSRWLockExclusive(&s_TextLock);
            const bool wanted = s_Text.wanted;
            const bool textChanged = s_Text.textDirty, selectionChanged = s_Text.selectionDirty;
            const bool layoutChanged = s_Text.layoutDirty;
            const int length = s_Text.length;
            const Text::CoreTextRange selection = s_Text.selection;
            s_Text.textDirty = s_Text.selectionDirty = s_Text.layoutDirty = false;
            ReleaseSRWLockExclusive(&s_TextLock);
            HRESULT hr = S_OK;
            if (wanted && !Read(s_TextUiFocused))
            {
                hr = s_EditContext->NotifyFocusEnter();
                if (SUCCEEDED(hr))
                {
                    InterlockedExchange(&s_TextUiFocused, 1);
                    Diagnose("CoreText text focus entered on native UI thread", S_OK);
                }
            }
            if (!wanted && Read(s_TextUiFocused))
            {
                hr = s_EditContext->NotifyFocusLeave();
                if (SUCCEEDED(hr))
                {
                    InterlockedExchange(&s_TextUiFocused, 0);
                    InterlockedExchange(&s_Composing, 0);
                }
            }
            if (SUCCEEDED(hr) && wanted)
            {
                if (textChanged) hr = s_EditContext->NotifyTextChanged({0, s_NotifiedLength}, length, selection);
                else if (selectionChanged) hr = s_EditContext->NotifySelectionChanged(selection);
                s_NotifiedLength = length;
                if (SUCCEEDED(hr) && layoutChanged) hr = s_EditContext->NotifyLayoutChanged();
            }
            if (FAILED(hr))
            {
                AcquireSRWLockExclusive(&s_TextLock);
                s_Text.textDirty |= textChanged;
                s_Text.selectionDirty |= selectionChanged;
                s_Text.layoutDirty |= layoutChanged;
                ReleaseSRWLockExclusive(&s_TextLock);
                Diagnose("CoreText focus/text/layout notification failed", hr);
            }
        }
        // No CoreDispatcher.RunAsync here: the manual-mapped game's dispatcher rejects
        // this cross-thread delegate with E_INVALIDARG. Render only publishes bounded
        // state; existing native UI callbacks service it on the recorded owner thread.
        static void ScheduleTextService()
        {
            if (!Read(s_Stop) && Ready() &&
                static_cast<DWORD>(Read(s_UiThreadId)) == GetCurrentThreadId())
                ServiceTextOnUiThread();
        }
        static void PlatformIme(ImGuiContext *context, ImGuiViewport *viewport, ImGuiPlatformImeData *data)
        {
            if (!data || !ImGui::GetCurrentContext()) return;
            const ImVec2 size = ImGui::GetIO().DisplaySize;
            if (!(size.x > 0) || !(size.y > 0)) return;
            AcquireSRWLockExclusive(&s_TextLock);
            s_Text.caretX = data->InputPos.x / size.x;
            s_Text.caretY = data->InputPos.y / size.y;
            s_Text.lineHeight = data->InputLineHeight / size.y;
            s_Text.layoutDirty = true;
            if (!data->WantTextInput) s_Text.wanted = false;
            const bool owned = s_Text.wanted;
            ReleaseSRWLockExclusive(&s_TextLock);
            ScheduleTextService();
            if (!owned && s_PreviousIme && s_PreviousIme != PlatformIme)
                s_PreviousIme(context, viewport, data);
        }

        static void Push(Event e)
        {
            if (Read(s_Stop)) return;
            e.tick = GetTickCount();
            AcquireSRWLockExclusive(&s_QueueLock);
            switch (e.kind)
            {
                case Kind::Key: if (e.code < 256) s_Raw.keys[e.code] = (e.flags & 1) != 0;
                    break;
                case Kind::Pointer:
                    s_Raw.x = e.x;
                    s_Raw.y = e.y;
                    s_Raw.position = true;
                    s_Raw.buttons = e.buttons;
                    break;
                case Kind::Focus:
                    s_Raw.focused = e.flags != 0;
                    // Focus regain reseeds actual held keys below; discard stale unfocused
                    // levels too, rather than carrying them into the next foreground session.
                    memset(s_Raw.keys, 0, sizeof(s_Raw.keys));
                    s_Raw.buttons = 0;
                    s_Raw.position = false;
                    break;
                case Kind::MouseReset: s_Raw.buttons = 0;
                    s_Raw.position = false;
                    break;
                default: break;
            }
            // Preserve the authoritative final state even if edges overflow. Drain drops
            // the incomplete sequence and reseeds held state in release-quarantine.
            if (s_Count == kCapacity)
            {
                s_Count = 0;
                s_Overflow = true;
            }
            s_Queue[s_Count++] = e;
            ReleaseSRWLockExclusive(&s_QueueLock);
        }

        static unsigned NormalizeKey(unsigned key, const Core::CorePhysicalKeyStatus &status)
        {
            if (key == VK_SHIFT) return status.ScanCode == 0x36 ? VK_RSHIFT : VK_LSHIFT;
            if (key == VK_CONTROL) return status.IsExtendedKey ? VK_RCONTROL : VK_LCONTROL;
            if (key == VK_MENU) return status.IsExtendedKey ? VK_RMENU : VK_LMENU;
            return key;
        }

        static void SeedHeld(Core::ICoreWindow *window)
        {
            // Registration/focus-recovery reconciliation only, never a background poller.
            for (unsigned key = 0; key < 256; ++key)
            {
                Core::CoreVirtualKeyStates state{};
                if (SUCCEEDED(window->GetKeyState(static_cast<ABI::Windows::System::VirtualKey>(key), &state)) &&
                    (state & Core::CoreVirtualKeyStates_Down))
                {
                    Event e{};
                    e.kind = Kind::Key;
                    e.code = key;
                    e.flags = 1u | 4u;
                    Push(e);
                }
            }
        }

        template<class KeyArgs>
        static HRESULT OnKey(KeyArgs *args, bool down)
        {
            Flight flight;
            ServiceTextOnUiThread();
            if (!args || !Ready()) return S_OK;
            ABI::Windows::System::VirtualKey key{};
            Core::CorePhysicalKeyStatus status{};
            if (SUCCEEDED(args->get_VirtualKey(&key)) && SUCCEEDED(args->get_KeyStatus(&status)))
            {
                Event e{};
                e.kind = Kind::Key;
                e.code = NormalizeKey(static_cast<unsigned>(key), status);
                e.flags = (down ? 1u : 0u) | (status.IsExtendedKey ? 2u : 0u) | (status.WasKeyDown ? 8u : 0u);
                if (TextInputComposing()) e.flags |= 16u; // candidate keys must not edit/submit ImGui
                Push(e); // repeats are deduplicated on the consumer; never synthesize text here
            }
            return S_OK;
        }

        static HRESULT OnPointer(Core::ICoreWindow *sender, Core::IPointerEventArgs *args, bool wheel)
        {
            Flight flight;
            ServiceTextOnUiThread();
            if (!sender || !args || !Ready()) return S_OK;
            ComPtr<Input::IPointerPoint> point;
            ComPtr<Input::IPointerPointProperties> properties;
            Foundation::Point position{};
            Foundation::Rect bounds{};
            if (FAILED(args->get_CurrentPoint(&point)) || !point ||
                FAILED(point->get_Properties(&properties)) || !properties ||
                FAILED(point->get_Position(&position)) || FAILED(sender->get_Bounds(&bounds)) ||
                !(bounds.Width > 0) || !(bounds.Height > 0))
                return S_OK;
            boolean buttons[5]{};
            if (FAILED(properties->get_IsLeftButtonPressed(&buttons[0])) ||
                FAILED(properties->get_IsRightButtonPressed(&buttons[1])) ||
                FAILED(properties->get_IsMiddleButtonPressed(&buttons[2])) ||
                FAILED(properties->get_IsXButton1Pressed(&buttons[3])) ||
                FAILED(properties->get_IsXButton2Pressed(&buttons[4])))
                return S_OK;
            Event e{};
            e.kind = Kind::Pointer;
            // PointerPoint.Position is window-relative DIP; Bounds.X/Y are screen-space.
            // Store ratios, not pixels: the render thread applies CURRENT backbuffer size.
            e.x = position.X / bounds.Width;
            e.y = position.Y / bounds.Height;
            for (unsigned i = 0; i < 5; ++i) if (buttons[i]) e.buttons |= 1u << i;
            Push(e);
            if (wheel)
            {
                INT32 delta = 0;
                boolean horizontal = false;
                if (SUCCEEDED(properties->get_MouseWheelDelta(&delta)) &&
                    SUCCEEDED(properties->get_IsHorizontalMouseWheel(&horizontal)))
                {
                    Event w{};
                    w.kind = Kind::Wheel;
                    // UWP +horizontal means right; ImGui +horizontal means left.
                    w.x = horizontal ? -static_cast<float>(delta) / WHEEL_DELTA : 0;
                    w.y = horizontal ? 0 : static_cast<float>(delta) / WHEEL_DELTA;
                    Push(w);
                }
            }
            return S_OK;
        }

        static bool RemoveOnUiThread()
        {
            const bool textRemoved = RemoveTextOnUiThread();
            if (!s_Window)
            {
                if (Read(s_Tokens)) Diagnose("UI unsubscribe lost CoreWindow while tokens remain", E_POINTER);
                return Read(s_Tokens) == 0;
            }
            bool ok = textRemoved;
#define REMOVE(ID, NAME) do { if(Read(s_Tokens)&(1L<<ID)) { \
  const HRESULT removed=s_Window->remove_##NAME(s_Token[ID]); \
  if(SUCCEEDED(removed)) InterlockedAnd(&s_Tokens,~(1L<<ID)); \
  else { ok=false; Diagnose("UI remove_" #NAME " failed",removed); } } } while(false)
            REMOVE(KeyDown, KeyDown);
            REMOVE(KeyUp, KeyUp);
            REMOVE(Character, CharacterReceived);
            REMOVE(Moved, PointerMoved);
            REMOVE(Pressed, PointerPressed);
            REMOVE(Released, PointerReleased);
            REMOVE(Wheel, PointerWheelChanged);
            REMOVE(Lost, PointerCaptureLost);
            REMOVE(Exited, PointerExited);
            REMOVE(Activated, Activated);
#undef REMOVE
            if (Read(s_Tokens) & (1L << Accelerator))
            {
                const HRESULT removed = s_Accelerators
                                            ? s_Accelerators->remove_AcceleratorKeyActivated(s_Token[Accelerator])
                                            : E_POINTER;
                if (SUCCEEDED(removed))
                    InterlockedAnd(&s_Tokens, ~(1L << Accelerator));
                else
                {
                    ok = false;
                    Diagnose("UI remove_AcceleratorKeyActivated failed", removed);
                }
            }
            if (!(Read(s_Tokens) & (1L << Accelerator))) s_Accelerators.Reset();
            if (!Read(s_Tokens)) s_Window.Reset();
            return ok;
        }

        static void RegisterOnUiThread(IUnknown *sender)
        {
            if (Read(s_Stop)) return;
            HRESULT hr = E_NOINTERFACE;
            // The pointer callback already supplies this window on its owning UI thread.
            // Never traverse CoreApplication.MainView from the injected worker thread.
            if (sender) hr = sender->QueryInterface(IID_PPV_ARGS(&s_Window));
            if (FAILED(hr) || !s_Window)
            {
                ComPtr<Core::ICoreWindowStatic> statics;
                hr = RoGetActivationFactory(HStringReference(RuntimeClass_Windows_UI_Core_CoreWindow).Get(),
                                            IID_PPV_ARGS(&statics));
                if (FAILED(hr))
                {
                    Diagnose("UI CoreWindow activation factory failed", hr);
                    return;
                }
                hr = statics->GetForCurrentThread(&s_Window);
                if (FAILED(hr) || !s_Window)
                {
                    Diagnose("UI CoreWindow.GetForCurrentThread failed/null", FAILED(hr) ? hr : E_POINTER);
                    return;
                }
            }
            ComPtr<Core::ICoreDispatcher> dispatcher;
            hr = s_Window->get_Dispatcher(&dispatcher);
            if (FAILED(hr) || !dispatcher)
            {
                Diagnose("UI CoreWindow.Dispatcher failed/null", FAILED(hr) ? hr : E_POINTER);
                s_Window.Reset();
                return;
            }
            AcquireSRWLockExclusive(&s_ControlLock);
            s_Dispatcher = dispatcher;
            InterlockedExchange(&s_UiThreadId, static_cast<LONG>(GetCurrentThreadId()));
            ReleaseSRWLockExclusive(&s_ControlLock);
#define ADD(ID, NAME, CALLBACK) do { auto handler=(CALLBACK); \
  hr=handler ? s_Window->add_##NAME(handler.Get(),&s_Token[ID]):E_OUTOFMEMORY; \
  if(FAILED(hr)) { Diagnose("UI CoreWindow.add_" #NAME " failed",hr); RemoveOnUiThread(); return; } InterlockedOr(&s_Tokens,1L<<ID); } while(false)
            ADD(KeyDown, KeyDown,
                (Callback<Handler<Core::KeyEventArgs>>([life=Lifetime{}](Core::ICoreWindow *,Core::IKeyEventArgs *a)->
                    HRESULT { return OnKey(a,true); })));
            ADD(KeyUp, KeyUp,
                (Callback<Handler<Core::KeyEventArgs>>([life=Lifetime{}](Core::ICoreWindow *,Core::IKeyEventArgs *a)->
                    HRESULT { return OnKey(a,false); })));
            ADD(Character, CharacterReceived,
                (Callback<Handler<Core::CharacterReceivedEventArgs>>([life=Lifetime{}](Core::ICoreWindow *,Core::
                        ICharacterReceivedEventArgs *a)->HRESULT {
                    Flight flight; UINT32 ch=0;
                    ServiceTextOnUiThread();
                    if(Ready() && !Read(s_TextUiFocused) && a && SUCCEEDED(a->get_KeyCode(&ch)) && ch>=32 && ch<=0x10FFFF) {
                    Event e{}; e.kind=Kind::Text; e.code=ch; Push(e);
                    }
                    return S_OK;
                    })));
#define POINTER(ID, NAME, IS_WHEEL) ADD(ID,NAME,(Callback<Handler<Core::PointerEventArgs>>([life=Lifetime{}](Core::ICoreWindow *s,Core::IPointerEventArgs *a)->HRESULT { return OnPointer(s,a,IS_WHEEL); })))
            POINTER(Moved, PointerMoved, false);
            POINTER(Pressed, PointerPressed, false);
            POINTER(Released, PointerReleased, false);
            POINTER(Wheel, PointerWheelChanged, true);
#undef POINTER
#define RESET_POINTER(ID, NAME) ADD(ID,NAME,(Callback<Handler<Core::PointerEventArgs>>([life=Lifetime{}](Core::ICoreWindow *,Core::IPointerEventArgs *)->HRESULT { \
  Flight flight; if(Ready()) { Event e{}; e.kind=Kind::MouseReset; Push(e); } return S_OK; })))
            RESET_POINTER(Lost, PointerCaptureLost);
            RESET_POINTER(Exited, PointerExited);
#undef RESET_POINTER
            ADD(Activated, Activated,
                (Callback<Handler<Core::WindowActivatedEventArgs>>([life=Lifetime{}](Core::ICoreWindow *s,Core::
                        IWindowActivatedEventArgs *a)->HRESULT {
                    Flight flight; Core::CoreWindowActivationState state{};
                    if(Ready() && a && SUCCEEDED(a->get_WindowActivationState(&state))) {
                    Event e{}; e.kind=Kind::Focus; e.flags=state!=Core::CoreWindowActivationState_Deactivated; Push(e);
                    if(e.flags && s) SeedHeld(s);
                    }
                    return S_OK;
                    })));
#undef ADD
            hr = s_Dispatcher.As(&s_Accelerators);
            if (FAILED(hr))
            {
                Diagnose("UI dispatcher accelerator QueryInterface failed", hr);
                RemoveOnUiThread();
                return;
            }
            auto accelerator = Callback<Foundation::ITypedEventHandler<Core::CoreDispatcher *,
                Core::AcceleratorKeyEventArgs *> >(
                [life=Lifetime{}](Core::ICoreDispatcher *, Core::IAcceleratorKeyEventArgs *a)-> HRESULT
                {
                    Flight flight;
                    Core::CoreAcceleratorKeyEventType type{};
                    if (a && SUCCEEDED(a->get_EventType(&type)))
                    {
                        if (type == Core::CoreAcceleratorKeyEventType_SystemKeyDown) return OnKey(a, true);
                        if (type == Core::CoreAcceleratorKeyEventType_SystemKeyUp) return OnKey(a, false);
                    }
                    return S_OK;
                });
            hr = accelerator
                     ? s_Accelerators->add_AcceleratorKeyActivated(accelerator.Get(), &s_Token[Accelerator])
                     : E_OUTOFMEMORY;
            if (FAILED(hr))
            {
                Diagnose("UI add_AcceleratorKeyActivated failed", hr);
                RemoveOnUiThread();
                return;
            }
            InterlockedOr(&s_Tokens, 1L << Accelerator);
            // One-time UWP state seed, NOT a polling loop. Held keys are quarantined so
            // attaching while Insert/a feature key is held does not generate a press.
            Event focus{};
            focus.kind = Kind::Focus;
            ComPtr<Core::ICoreWindow5> window5;
            Core::CoreWindowActivationMode activation{};
            focus.flags = SUCCEEDED(s_Window.As(&window5)) &&
                          SUCCEEDED(window5->get_ActivationMode(&activation)) &&
                          activation == Core::CoreWindowActivationMode_ActivatedInForeground;
            Push(focus);
            SeedHeld(s_Window.Get());
            if (Read(s_Stop))
            {
                RemoveOnUiThread();
                return;
            }
            InterlockedExchange(&s_Ready, 1);
            const HRESULT textResult = RegisterTextOnUiThread();
            if (FAILED(textResult))
            {
                Diagnose("CoreText initialization failed", textResult);
                RemoveTextOnUiThread();
            }
            Diagnose(SUCCEEDED(textResult) ? "CoreWindow and CoreText subscribed on native UI thread" :
                "CoreWindow ready; CoreText initialization failed", textResult);
        }

        static void TryAttachOnNativeUiThread(IUnknown *sender)
        {
            if (Read(s_Stop))
            {
                ServiceShutdownOnUiThread();
                return;
            }
            if (Ready() || !Read(s_Started)) return;
            const DWORD now = GetTickCount();
            const DWORD last = static_cast<DWORD>(Read(s_LastAttempt));
            // A real window sender takes priority over relative-device probes; a
            // background relative callback must not starve the owning UI thread.
            if (!sender && last && static_cast<DWORD>(now - last) < 500) return;
            if (InterlockedCompareExchange(&s_Attaching, 1, 0)) return;
            struct Done
            {
                ~Done()
                {
                    InterlockedExchange(&s_Attaching, 0);
                }
            } done;
            if (Read(s_Stop) || Ready()) return;
            InterlockedExchange(&s_LastAttempt, static_cast<LONG>(now));
            if (Read(s_Tokens) && !RemoveOnUiThread())
            {
                Diagnose("UI partial subscription cleanup pending", E_PENDING);
                return;
            }
            RegisterOnUiThread(sender);
        }

        using PointerBootstrapFn = char (__fastcall *)(void *, void *, void *);
        using RelativeBootstrapFn = void (__fastcall *)(void *, void *, void *);

        static char __fastcall PointerBootstrapHook(void *page, void *sender, void *args)
        {
            InterlockedIncrement(&s_InFlight);
            __try
            {
                __try
                {
                    TryAttachOnNativeUiThread(static_cast<IUnknown *>(sender));
                } __except (
                    EXCEPTION_EXECUTE_HANDLER)
                {
                    InterlockedExchange(&s_Attaching, 0);
                    Diagnose("native pointer bootstrap fault", static_cast<HRESULT>(GetExceptionCode()));
                }
                return reinterpret_cast<PointerBootstrapFn>(s_PointerBootstrap.trampoline)(page, sender, args);
            } __finally
            {
                InterlockedDecrement(&s_InFlight);
            }
        }

        static void __fastcall RelativeBootstrapHook(void *page, void *sender, void *args)
        {
            InterlockedIncrement(&s_InFlight);
            __try
            {
                __try
                {
                    TryAttachOnNativeUiThread(nullptr);
                } __except (EXCEPTION_EXECUTE_HANDLER)
                {
                    InterlockedExchange(&s_Attaching, 0);
                    Diagnose("native relative-mouse bootstrap fault", static_cast<HRESULT>(GetExceptionCode()));
                }
                reinterpret_cast<RelativeBootstrapFn>(s_RelativeBootstrap.trampoline)(page, sender, args);
            } __finally
            {
                InterlockedDecrement(&s_InFlight);
            }
        }

        // Protected by s_ControlLock. A terminal action must release its async resources
        // as well as our interface reference; owners/in-flight still gate image teardown.
        static void ReapAction()
        {
            if (!s_Action) return;
            ComPtr<IAsyncInfo> info;
            HRESULT hr = s_Action.As(&info);
            if (FAILED(hr))
            {
                Diagnose("UI remove action IAsyncInfo query failed", hr);
                return;
            }
            Foundation::AsyncStatus status{};
            hr = info->get_Status(&status);
            if (FAILED(hr))
            {
                Diagnose("UI remove action status query failed", hr);
                return;
            }
            InterlockedExchange(&s_ActionStatus, static_cast<LONG>(status));
            if (status == Foundation::AsyncStatus::Started) return;
            hr = s_Action->GetResults();
            if (FAILED(hr)) Diagnose("UI remove action completed with an error", hr);
            hr = info->Close();
            if (FAILED(hr))
            {
                Diagnose("UI remove action Close failed", hr);
                return;
            }
            s_Action.Reset();
            InterlockedExchange(&s_Pending, 0);
        }

        static bool ScheduleRemove()
        {
            if (!s_Dispatcher || s_Action || Read(s_Pending)) return false;
            auto handler = Callback<Core::IDispatchedHandler>([life=Lifetime{}]()-> HRESULT
            {
                Flight flight;
                InterlockedIncrement(&s_RemoveRuns);
                // Never treat successful dispatch as successful removal of event tokens.
                return RemoveOnUiThread() ? S_OK : E_FAIL;
            });
            if (!handler)
            {
                Diagnose("UI remove handler allocation failed", E_OUTOFMEMORY);
                return false;
            }
            InterlockedExchange(&s_Pending, 1);
            InterlockedExchange(&s_ActionStatus, static_cast<LONG>(Foundation::AsyncStatus::Started));
            const HRESULT hr = s_Dispatcher->RunAsync(Core::CoreDispatcherPriority_Normal, handler.Get(), &s_Action);
            if (FAILED(hr))
            {
                Diagnose("UI remove RunAsync failed", hr);
                InterlockedExchange(&s_Pending, 0);
                s_Action.Reset();
                return false;
            }
            return true;
        }

        // The render path has already drained before these coordinator-only diagnostics.
        // UI callbacks use Diagnose (queue-owned state), never the shared log mapping.
        static void ReportShutdownState(const char *stage)
        {
            ReportDiagnostic();
            DllLogger::Log("INPUT:UNLOAD", stage);
            DllLogger::LogAddr("INPUT:UNLOAD", "tokens=0x", static_cast<unsigned long>(Read(s_Tokens)), "");
            DllLogger::LogAddr("INPUT:UNLOAD", "delegateOwners=0x", static_cast<unsigned long>(Read(s_DelegateOwners)),
                               "");
            DllLogger::LogAddr("INPUT:UNLOAD", "inFlight=0x", static_cast<unsigned long>(Read(s_InFlight)), "");
            DllLogger::LogAddr("INPUT:UNLOAD", "attaching=0x", static_cast<unsigned long>(Read(s_Attaching)), "");
            DllLogger::LogAddr("INPUT:UNLOAD", "pendingAction=0x", static_cast<unsigned long>(Read(s_Pending)), "");
            DllLogger::LogAddr("INPUT:UNLOAD", "actionStatus=0x", static_cast<unsigned long>(Read(s_ActionStatus)), "");
            DllLogger::LogAddr("INPUT:UNLOAD", "removeRuns=0x", static_cast<unsigned long>(Read(s_RemoveRuns)), "");
        }

        // Everything below is owned by Present (or teardown after Present has drained).
        static bool s_Keys[256]{}, s_Quarantine[256]{}, s_Focused = false, s_LastVisible = false;
        static unsigned s_Buttons = 0;
        static float s_MouseX = 0, s_MouseY = 0;
        static bool s_HasPosition = false;
        static int s_Config[6]{};
        static unsigned s_CapturePhase[5]{};
        static bool s_UiCaptured[256]{};

        struct CaptureRegion
        {
            float left = 0, top = 0, right = 0, bottom = 0;
            int frame = -1;
        };

        static CaptureRegion s_CancelRegions[5]{};
        static_assert(static_cast<unsigned>(CaptureBinding::Count) == 5, "capture slot mismatch");

        static void ClearCaptureUi()
        {
            memset(s_UiCaptured, 0, sizeof(s_UiCaptured));
            for (auto &region: s_CancelRegions) region = CaptureRegion{};
        }

        static bool CapturedKeyHeld()
        {
            for (unsigned i = 0; i < 256; ++i) if (s_UiCaptured[i] && s_Keys[i]) return true;
            return false;
        }

        static constexpr unsigned kMouseVk[5] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2};

        static void AggregateModifiers()
        {
            s_Keys[VK_SHIFT] = s_Keys[VK_LSHIFT] || s_Keys[VK_RSHIFT];
            s_Keys[VK_CONTROL] = s_Keys[VK_LCONTROL] || s_Keys[VK_RCONTROL];
            s_Keys[VK_MENU] = s_Keys[VK_LMENU] || s_Keys[VK_RMENU];
        }

        static ImGuiKey TranslateKey(unsigned key, bool extended = false)
        {
            if (key >= 'A' && key <= 'Z') return static_cast<ImGuiKey>(ImGuiKey_A + key - 'A');
            if (key >= '0' && key <= '9') return static_cast<ImGuiKey>(ImGuiKey_0 + key - '0');
            if (key >= VK_F1 && key <= VK_F24) return static_cast<ImGuiKey>(ImGuiKey_F1 + key - VK_F1);
            if (key >= VK_NUMPAD0 && key <= VK_NUMPAD9)
                return static_cast<ImGuiKey>(
                    ImGuiKey_Keypad0 + key - VK_NUMPAD0);
            switch (key)
            {
                case VK_TAB: return ImGuiKey_Tab;
                case VK_LEFT: return ImGuiKey_LeftArrow;
                case VK_RIGHT: return ImGuiKey_RightArrow;
                case VK_UP: return ImGuiKey_UpArrow;
                case VK_DOWN: return ImGuiKey_DownArrow;
                case VK_PRIOR: return ImGuiKey_PageUp;
                case VK_NEXT: return ImGuiKey_PageDown;
                case VK_HOME: return ImGuiKey_Home;
                case VK_END: return ImGuiKey_End;
                case VK_INSERT: return ImGuiKey_Insert;
                case VK_DELETE: return ImGuiKey_Delete;
                case VK_BACK: return ImGuiKey_Backspace;
                case VK_SPACE: return ImGuiKey_Space;
                case VK_RETURN: return extended ? ImGuiKey_KeypadEnter : ImGuiKey_Enter;
                case VK_ESCAPE: return ImGuiKey_Escape;
                case VK_OEM_7: return ImGuiKey_Apostrophe;
                case VK_OEM_COMMA: return ImGuiKey_Comma;
                case VK_OEM_MINUS: return ImGuiKey_Minus;
                case VK_OEM_PERIOD: return ImGuiKey_Period;
                case VK_OEM_2: return ImGuiKey_Slash;
                case VK_OEM_1: return ImGuiKey_Semicolon;
                case VK_OEM_PLUS: return ImGuiKey_Equal;
                case VK_OEM_4: return ImGuiKey_LeftBracket;
                case VK_OEM_5: return ImGuiKey_Backslash;
                case VK_OEM_6: return ImGuiKey_RightBracket;
                case VK_OEM_3: return ImGuiKey_GraveAccent;
                case VK_CAPITAL: return ImGuiKey_CapsLock;
                case VK_SCROLL: return ImGuiKey_ScrollLock;
                case VK_NUMLOCK: return ImGuiKey_NumLock;
                case VK_SNAPSHOT: return ImGuiKey_PrintScreen;
                case VK_PAUSE: return ImGuiKey_Pause;
                case VK_DECIMAL: return ImGuiKey_KeypadDecimal;
                case VK_DIVIDE: return ImGuiKey_KeypadDivide;
                case VK_MULTIPLY: return ImGuiKey_KeypadMultiply;
                case VK_SUBTRACT: return ImGuiKey_KeypadSubtract;
                case VK_ADD: return ImGuiKey_KeypadAdd;
                case VK_LSHIFT: return ImGuiKey_LeftShift;
                case VK_RSHIFT: return ImGuiKey_RightShift;
                case VK_LCONTROL: return ImGuiKey_LeftCtrl;
                case VK_RCONTROL: return ImGuiKey_RightCtrl;
                case VK_LMENU: return ImGuiKey_LeftAlt;
                case VK_RMENU: return ImGuiKey_RightAlt;
                case VK_LWIN: return ImGuiKey_LeftSuper;
                case VK_RWIN: return ImGuiKey_RightSuper;
                case VK_APPS: return ImGuiKey_Menu;
                default: return ImGuiKey_None;
            }
        }

        static void Modifiers(ImGuiIO &io)
        {
            io.AddKeyEvent(ImGuiMod_Ctrl, s_Keys[VK_CONTROL]);
            io.AddKeyEvent(ImGuiMod_Shift, s_Keys[VK_SHIFT]);
            io.AddKeyEvent(ImGuiMod_Alt, s_Keys[VK_MENU]);
            io.AddKeyEvent(ImGuiMod_Super, s_Keys[VK_LWIN] || s_Keys[VK_RWIN]);
        }

        static void QuarantineHeld()
        {
            for (unsigned i = 0; i < 256; ++i) if (s_Keys[i]) s_Quarantine[i] = true;
        }

        static bool Down(int key)
        {
            return key > 0 && key < 256 && s_Keys[key];
        }

        static bool Usable(int key)
        {
            return Down(key) && !s_Quarantine[key];
        }

        static void CancelCaptures(MenuSharedState *p)
        {
            memset(s_CapturePhase, 0, sizeof(s_CapturePhase));
            for (auto &region: s_CancelRegions) region = CaptureRegion{};
            if (p)
            {
                InterlockedExchange(&p->respawnCaptureReq, 0);
                InterlockedExchange(&p->indicatorEditCaptureReq, 0);
                InterlockedExchange(&p->aimCaptureReq, 0);
                InterlockedExchange(&p->flyUpCaptureReq, 0);
                InterlockedExchange(&p->flyDownCaptureReq, 0);
            }
        }

        static bool AnyDown()
        {
            for (unsigned i = 1; i < 256; ++i) if (s_Keys[i]) return true;
            return false;
        }

        static void KeyName(unsigned key, char *name, size_t capacity)
        {
            strncpy_s(name, capacity, KeyNames::Name(static_cast<int>(key)), _TRUNCATE);
        }

        static bool OnCaptureCancel(unsigned slot, unsigned pressed)
        {
            if (pressed != VK_LBUTTON || !s_HasPosition) return false;
            const auto &r = s_CancelRegions[slot];
            // Drain precedes NewFrame; only the last rendered rectangle is valid.
            if (r.frame != ImGui::GetFrameCount() || r.frame <= 0) return false;
            const ImGuiIO &io = ImGui::GetIO();
            const float x = s_MouseX * io.DisplaySize.x, y = s_MouseY * io.DisplaySize.y;
            return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
        }

        static bool Capture(MenuSharedState *p, unsigned pressed, bool *consumed = nullptr)
        {
            if (consumed) *consumed = false;
            if (!p) return false;
            volatile LONG *requests[] = {
                &p->respawnCaptureReq, &p->indicatorEditCaptureReq, &p->aimCaptureReq, &p->flyUpCaptureReq,
                &p->flyDownCaptureReq
            };
            volatile LONG *keys[] = {
                reinterpret_cast<volatile LONG *>(&p->respawnKeyVk),
                reinterpret_cast<volatile LONG *>(&p->indicatorEditKeyVk), &p->aimKeyVk, &p->flyUpKeyVk,
                &p->flyDownKeyVk
            };
            char *names[] = {
                p->respawnKeyName, p->indicatorEditKeyName, p->aimKeyName, p->flyUpKeyName, p->flyDownKeyName
            };
            bool active = false;
            for (unsigned i = 0; i < 5; ++i)
            {
                const LONG request = Read(*requests[i]);
                if (request != 1)
                {
                    if (request == 2)
                        InterlockedExchange(requests[i], 0);
                    s_CapturePhase[i] = 0;
                    s_CancelRegions[i] = CaptureRegion{};
                    continue;
                }
                active = true;
                if (!s_CapturePhase[i]) s_CapturePhase[i] = 1;
                // All five bindings wait for the activating click AND held keys to release.
                if (s_CapturePhase[i] == 1 && !AnyDown()) s_CapturePhase[i] = 2;
                if (pressed == VK_ESCAPE)
                {
                    InterlockedExchange(requests[i], 0);
                    s_CapturePhase[i] = 0;
                    s_CancelRegions[i] = CaptureRegion{};
                    if (consumed) *consumed = true;
                    continue;
                }
                if (s_CapturePhase[i] != 2 || !pressed || pressed == VK_INSERT) continue;
                // A click on Cancel remains a UI click, never a new Left Mouse binding.
                if (OnCaptureCancel(i, pressed)) continue;
                unsigned key = pressed;
                if (key == VK_LSHIFT || key == VK_RSHIFT) key = VK_SHIFT;
                if (key == VK_LCONTROL || key == VK_RCONTROL) key = VK_CONTROL;
                if (key == VK_LMENU || key == VK_RMENU) key = VK_MENU;
                KeyName(key, names[i], 16);
                InterlockedExchange(keys[i], static_cast<LONG>(key));
                InterlockedIncrement(&p->dllDirtySeq);
                InterlockedExchange(requests[i], 0);
                s_CapturePhase[i] = 0;
                s_CancelRegions[i] = CaptureRegion{};
                QuarantineHeld(); // A held binding must be released before gameplay activation.
                if (consumed) *consumed = true;
                break; // One physical press commits at most one binding.
            }
            return active;
        }

        static void ReadConfig(MenuSharedState *p, int (&keys)[6])
        {
            keys[0] = p->aimKeyVk ? static_cast<int>(p->aimKeyVk) : VK_RBUTTON;
            keys[1] = p->flyUpKeyVk ? static_cast<int>(p->flyUpKeyVk) : VK_SPACE;
            keys[2] = p->flyDownKeyVk ? static_cast<int>(p->flyDownKeyVk) : VK_CONTROL;
            keys[3] = static_cast<int>(p->respawnKeyVk);
            keys[4] = static_cast<int>(p->indicatorEditKeyVk);
            keys[5] = VK_CONTROL;
        }

        static void HeldOutputs(MenuSharedState *p, bool blocked)
        {
            if (!p) return;
            const bool enabled = s_Focused && !blocked && Ready();
            InterlockedExchange(&p->aimKeyDown, enabled && !p->aimKeyMode && Usable(s_Config[0]));
            if (!enabled || !p->aimKeyMode)
                InterlockedExchange(&p->aimKeyActive, 0);
            InterlockedExchange(&p->flyUpKeyDown, enabled && Usable(s_Config[1]));
            InterlockedExchange(&p->flyDownKeyDown, enabled && Usable(s_Config[2]));
        }

        static void Visibility(ImGuiIO &io, bool visible, MenuSharedState *p)
        {
            if (visible == s_LastVisible) return;
            s_LastVisible = visible;
            QuarantineHeld();
            ClearCaptureUi();
            io.ClearEventsQueue();
            io.ClearInputKeys();
            io.ClearInputMouse();
            io.AddFocusEvent(s_Focused);
            if (visible) Modifiers(io);
            else CancelCaptures(p);
        }

        static void ResetConsumer(ImGuiIO &io, MenuSharedState *p)
        {
            memset(s_Keys, 0, sizeof(s_Keys));
            memset(s_Quarantine, 0, sizeof(s_Quarantine));
            s_Buttons = 0;
            s_HasPosition = false;
            ClearCaptureUi();
            io.ClearEventsQueue();
            io.ClearInputKeys();
            io.ClearInputMouse();
            io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
            CancelCaptures(p);
            if (p)
            {
                SharedInput::PublishLeftButton(p, false, false, GetTickCount());
                HeldOutputs(p, true);
            }
        }
    } // namespace


    static int Utf8PrefixLength(const char *text, int bytes)
    {
        return bytes > 0 ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, bytes, nullptr, 0) : 0;
    }
    int TextInputCallback(ImGuiInputTextCallbackData *data)
    {
        if (!data || !data->Buf || data->BufSize < 2) return 0;
        AcquireSRWLockExclusive(&s_TextLock);
        s_Text.maxBytes = data->BufSize;
        if (s_Text.revision != s_Text.applied)
        {
            char utf8[kTextCapacity * 4]{};
            const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, s_Text.text,
                s_Text.length, utf8, sizeof(utf8) - 1, nullptr, nullptr);
            if ((!s_Text.length || bytes > 0) && bytes < data->BufSize)
            {
                utf8[bytes] = 0;
                if (strcmp(data->Buf, utf8))
                {
                    data->DeleteChars(0, data->BufTextLen);
                    data->InsertChars(0, utf8);
                }
                const int start = s_Text.selection.StartCaretPosition, end = s_Text.selection.EndCaretPosition;
                data->SelectionStart = start ? WideCharToMultiByte(CP_UTF8, 0, s_Text.text, start, nullptr, 0, nullptr, nullptr) : 0;
                data->SelectionEnd = end ? WideCharToMultiByte(CP_UTF8, 0, s_Text.text, end, nullptr, 0, nullptr, nullptr) : 0;
                data->CursorPos = data->SelectionEnd;
                s_Text.applied = s_Text.revision;
            }
        }
        else
        {
            wchar_t wide[kTextCapacity]{};
            const int length = data->BufTextLen ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                data->Buf, data->BufTextLen, wide, kTextCapacity - 1) : 0;
            // STB keeps collapsed select_start/end unchanged for plain arrow movement.
            // With no selection CursorPos is authoritative, not those stale endpoints.
            const bool selected = data->SelectionStart != data->SelectionEnd;
            const int a = Utf8PrefixLength(data->Buf, selected ? data->SelectionStart : data->CursorPos);
            const int b = Utf8PrefixLength(data->Buf, selected ? data->SelectionEnd : data->CursorPos);
            if ((!data->BufTextLen || length > 0) && a >= 0 && b >= 0)
            {
                const Text::CoreTextRange selection{a < b ? a : b, a < b ? b : a};
                if (s_Text.length != length || memcmp(s_Text.text, wide, length * sizeof(wchar_t)))
                {
                    memcpy(s_Text.text, wide, (length + 1) * sizeof(wchar_t));
                    s_Text.length = length;
                    s_Text.textDirty = true;
                }
                if (s_Text.selection.StartCaretPosition != selection.StartCaretPosition ||
                    s_Text.selection.EndCaretPosition != selection.EndCaretPosition)
                {
                    s_Text.selection = selection;
                    s_Text.selectionDirty = true;
                }
            }
        }
        ReleaseSRWLockExclusive(&s_TextLock);
        return 0;
    }
    void SetTextInputActive(bool active, float left, float top, float right, float bottom)
    {
        active = active && Ready() && GameFocused();
        const ImVec2 size = ImGui::GetCurrentContext() ? ImGui::GetIO().DisplaySize : ImVec2(1, 1);
        AcquireSRWLockExclusive(&s_TextLock);
        s_Text.wanted = active;
        if (active && size.x > 0 && size.y > 0)
        {
            const float l = left / size.x, t = top / size.y, r = right / size.x, b = bottom / size.y;
            if (s_Text.left != l || s_Text.top != t || s_Text.right != r || s_Text.bottom != b)
            {
                s_Text.left = l; s_Text.top = t; s_Text.right = r; s_Text.bottom = b;
                s_Text.layoutDirty = true;
            }
        }
        ReleaseSRWLockExclusive(&s_TextLock);
        ScheduleTextService();
    }
    bool TextInputComposing()
    {
        const ULONGLONG ended = static_cast<ULONGLONG>(InterlockedCompareExchange64(&s_CompositionEnded, 0, 0));
        return Read(s_Composing) || (ended && GetTickCount64() - ended < 100);
    }
    void ClearTextInput()
    {
        AcquireSRWLockExclusive(&s_TextLock);
        s_Text.text[0] = 0; s_Text.length = 0; s_Text.selection = {};
        s_Text.applied = ++s_Text.revision;
        s_Text.textDirty = s_Text.selectionDirty = true;
        ReleaseSRWLockExclusive(&s_TextLock);
        ScheduleTextService();
    }

    void SetCaptureCancelRegion(CaptureBinding binding, float left, float top, float right, float bottom)
    {
        const unsigned slot = static_cast<unsigned>(binding);
        if (slot >= static_cast<unsigned>(CaptureBinding::Count)) return;
        s_CancelRegions[slot] = {left, top, right, bottom, ImGui::GetFrameCount()};
    }

    bool Ready()
    {
        return Read(s_Ready) != 0 && !Read(s_Stop);
    }

    bool Initialize()
    {
        if (InterlockedCompareExchange(&s_Started, 1, 0)) return Ready() || Read(s_Armed) != 0;
        const auto &pointer = Bootstrap::kPointerMoved;
        const auto &relative = Bootstrap::kRelativeMouseMoved;
        const uintptr_t pointerAddress = Memory::FindUniquePattern(GAME_MODULE, pointer.bytes, pointer.mask);
        const uintptr_t relativeAddress = Memory::FindUniquePattern(GAME_MODULE, relative.bytes, relative.mask);
        if (!pointerAddress)
        {
            Diagnose("PointerMoved bootstrap AOB missing/non-unique", HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
            return false;
        }
        if (!relativeAddress)
        {
            Diagnose("RelativeMouseMoved bootstrap AOB missing/non-unique", HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
            return false;
        }
        bool ok = RetainedDetourEnable(&s_PointerBootstrap, pointerAddress,
                                       reinterpret_cast<void *>(&PointerBootstrapHook), pointer.span) != FALSE;
        if (ok)
            ok = RetainedDetourEnable(&s_RelativeBootstrap, relativeAddress,
                                      reinterpret_cast<void *>(&RelativeBootstrapHook), relative.span) != FALSE;
        if (!ok)
        {
            const DWORD error = GetLastError();
            RetainedDetourDisable(&s_RelativeBootstrap);
            RetainedDetourDisable(&s_PointerBootstrap);
            Diagnose("native UI bootstrap installation failed", HRESULT_FROM_WIN32(error ? error : ERROR_GEN_FAILURE));
        } else
        {
            InterlockedExchange(&s_Armed, 1);
            DllLogger::Log("INPUT:NATIVE", "UI bootstrap hooks armed; registration waits for native mouse callback");
        }
        return ok;
    }

    void ObserveGameInsert(bool down)
    {
        if (Read(s_Stop) || !Read(s_Started)) return;
        const bool old = InterlockedExchange(&s_InsertDown, down ? 1 : 0) != 0;
        if (!InterlockedExchange(&s_InsertSampled, 1)) return;
        // Tap the game's EXISTING logical Insert sampler; no extra input polling.
        if (down && !old)
            InterlockedIncrement(&s_InsertEdges);
    }

    bool GameFocused()
    {
        AcquireSRWLockShared(&s_QueueLock);
        const bool focused = s_Raw.focused;
        ReleaseSRWLockShared(&s_QueueLock);
        return Ready() && focused;
    }

    void Drain(ImGuiIO &io, bool &menuVisible)
    {
        Event batch[kCapacity]{};
        Snapshot raw{};
        unsigned count = 0;
        bool overflow = false;
        AcquireSRWLockExclusive(&s_QueueLock);
        count = s_Count;
        memcpy(batch, s_Queue, sizeof(Event) * count);
        s_Count = 0;
        overflow = s_Overflow;
        s_Overflow = false;
        raw = s_Raw;
        ReleaseSRWLockExclusive(&s_QueueLock);
        AcquireSRWLockExclusive(&s_ControlLock);
        ReapAction();
        ReleaseSRWLockExclusive(&s_ControlLock);
        ReportDiagnostic();
        MenuSharedState *p = UIMenu::GetMenuSharedState();
        static unsigned lastBootstrapEdge = 0;
        const unsigned bootstrapEdge = static_cast<unsigned>(Read(s_InsertEdges));
        const unsigned bootstrapDelta = bootstrapEdge - lastBootstrapEdge;
        lastBootstrapEdge = bootstrapEdge;
        if ((bootstrapDelta & 1u) && (menuVisible || MenuInputGate::Ready()))
        {
            menuVisible = !menuVisible;
            DllLogger::Log("INPUT:NATIVE", "Insert edge from native game input binding");
        }
        if (!Ready())
        {
            ResetConsumer(io, p);
            // Pending registration no longer forces menuVisible=false every frame.
            // Opening forces the existing native cursor policy visible; its subsequent
            // CoreWindow pointer event completes registration on the correct thread.
            MenuInputGate::SetMenuVisible(menuVisible);
            return;
        }
        io.BackendPlatformName = "Kyrillos_UWP_events";
        if (!s_ImeInstalled)
        {
            s_PreviousIme = ImGui::GetPlatformIO().Platform_SetImeDataFn;
            ImGui::GetPlatformIO().Platform_SetImeDataFn = PlatformIme;
            s_ImeInstalled = true;
        }
        if (!menuVisible || !s_Focused) SetTextInputActive(false);
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        Visibility(io, menuVisible, p);
        if (p)
        {
            int config[6]{};
            ReadConfig(p, config);
            for (unsigned i = 0; i < 6; ++i)
                if (config[i] != s_Config[i])
                {
                    if (Down(config[i])) s_Quarantine[config[i]] = true;
                    if (i == 0)
                        InterlockedExchange(&p->aimKeyActive, 0);
                    s_Config[i] = config[i];
                }
            Capture(p, 0);
        }
        if (overflow)
        {
            ResetConsumer(io, p);
            memcpy(s_Keys, raw.keys, sizeof(s_Keys));
            s_Buttons = raw.buttons;
            for (unsigned b = 0; b < 5; ++b) s_Keys[kMouseVk[b]] = (s_Buttons & (1u << b)) != 0;
            AggregateModifiers();
            QuarantineHeld();
            s_Focused = raw.focused;
            s_MouseX = raw.x;
            s_MouseY = raw.y;
            s_HasPosition = raw.position;
            io.AddFocusEvent(s_Focused);
            count = 0;
            DllLogger::Log("INPUT:NATIVE", "queue overflow: edges discarded; final held state quarantined");
        }
        for (unsigned i = 0; i < count; ++i)
        {
            const Event &e = batch[i];
            if (e.kind == Kind::Focus)
            {
                s_Focused = e.flags != 0;
                // Both focus edges reset transient state. UI-thread recovery seeds held
                // keys explicitly, tagged as non-press/quarantined records.
                ResetConsumer(io, p);
                io.AddFocusEvent(s_Focused);
                continue;
            }
            if (e.kind == Kind::MouseReset)
            {
                for (unsigned b = 0; b < 5; ++b)
                {
                    s_Keys[kMouseVk[b]] = false;
                    s_Quarantine[kMouseVk[b]] = false;
                    s_UiCaptured[kMouseVk[b]] = false;
                    io.AddMouseButtonEvent(b, false);
                }
                s_Buttons = 0;
                s_HasPosition = false;
                io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
                continue;
            }
            if (e.kind == Kind::Text)
            {
                if (menuVisible && s_Focused && !CapturedKeyHeld())
                {
                    // CharacterReceived already carries translated text (including AltGr).
                    if (e.code <= 0xFFFF) io.AddInputCharacterUTF16(static_cast<ImWchar16>(e.code));
                    else io.AddInputCharacter(e.code);
                }
                continue;
            }
            if (e.kind == Kind::Wheel)
            {
                if (menuVisible && s_Focused) io.AddMouseWheelEvent(e.x, e.y);
                continue;
            }
            if (e.kind == Kind::Pointer)
            {
                s_MouseX = e.x;
                s_MouseY = e.y;
                s_HasPosition = true;
                // Mouse remains available to the existing HUD indicator editor when the
                // main menu is hidden; keyboard navigation/text are menu-only.
                if (s_Focused) io.AddMousePosEvent(e.x * io.DisplaySize.x, e.y * io.DisplaySize.y);
            }
            // One keyboard edge, or the five button levels in one CoreWindow packet.
            const unsigned transitions = e.kind == Kind::Pointer ? 5 : 1;
            for (unsigned t = 0; t < transitions; ++t)
            {
                const unsigned key = e.kind == Kind::Pointer ? kMouseVk[t] : e.code;
                if (key >= 256) continue;
                const bool down = e.kind == Kind::Pointer ? (e.buttons & (1u << t)) != 0 : (e.flags & 1) != 0;
                const bool previous = s_Keys[key];
                bool old[6]{};
                for (unsigned k = 0; k < 6; ++k) old[k] = Down(s_Config[k]);
                s_Keys[key] = down;
                AggregateModifiers();
                if (!down) s_Quarantine[key] = false;
                static constexpr unsigned modifiers[] = {VK_SHIFT, VK_CONTROL, VK_MENU};
                for (unsigned mod: modifiers) if (!s_Keys[mod]) s_Quarantine[mod] = false;
                const bool seeded = e.kind == Kind::Key && (
                                        (e.flags & 4) != 0 || (!previous && down && (e.flags & 8) != 0));
                if (seeded && down)
                {
                    s_Quarantine[key] = true;
                    QuarantineHeld();
                }
                const bool press = down && !previous && !seeded && s_Focused;
                // Insert has ONE producer: the existing game binding hook. CoreWindow
                // copies remain visible to key state/capture but never toggle a second time.
                bool consumed = false;
                const bool capturing = p && Capture(p, press ? key : 0, &consumed);
                if (consumed) s_UiCaptured[key] = true;
                if (p && press && !menuVisible && !capturing && key != VK_INSERT)
                {
                    if (p->aimKeyMode && !old[0] && Usable(s_Config[0]))
                        InterlockedExchange(
                            &p->aimKeyActive, Read(p->aimKeyActive) ^ 1);
                    if (!old[3] && Usable(s_Config[3]))
                        InterlockedIncrement(&p->respawnKeySeq);
                    if (!old[4] && Usable(s_Config[4]))
                        InterlockedIncrement(&p->indicatorEditKeySeq);
                    if (!old[5] && Usable(s_Config[5]))
                        InterlockedIncrement(&p->underMapToggleKeySeq);
                }
                if (e.kind == Kind::Pointer)
                {
                    if (down) s_Buttons |= 1u << t;
                    else s_Buttons &= ~(1u << t);
                    if (s_Focused && previous != down && !s_UiCaptured[key]) io.AddMouseButtonEvent(t, down);
                    if (p && t == 0 && previous != down)
                    {
                        const bool output = s_Focused && !menuVisible && Usable(VK_LBUTTON);
                        SharedInput::PublishLeftButton(p, output, press && output, e.tick);
                    }
                } else if (menuVisible && s_Focused && previous != down && key != VK_INSERT && !s_UiCaptured[key])
                {
                    Modifiers(io);
                    const ImGuiKey translated = TranslateKey(key, (e.flags & 2) != 0);
                    if (translated != ImGuiKey_None) io.AddKeyEvent(translated, down && !(e.flags & 16u));
                }
                // Suppress both halves of a captured click, so it cannot re-open capture.
                if (!down) s_UiCaptured[key] = false;
            }
        }
        if (s_Focused && s_HasPosition) io.AddMousePosEvent(s_MouseX * io.DisplaySize.x, s_MouseY * io.DisplaySize.y);
        else io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        MenuInputGate::SetMenuVisible(menuVisible);
        if (p)
        {
            // Refresh the transport freshness lease from event-owned held state. This
            // is not physical input polling and never increments the press sequence.
            SharedInput::PublishLeftButton(p, s_Focused && !menuVisible && Usable(VK_LBUTTON), false, GetTickCount());
            HeldOutputs(p, menuVisible);
        }
    }

    void ServiceShutdownOnUiThread()
    {
        if (!Read(s_Stop)) { ServiceTextOnUiThread(); return; }
        // The existing game input hook continues even after overlay Present detaches.
        // Unsubscribe on the recorded CoreWindow owner, without relying solely on a
        // queued RunAsync job being serviced by the game's particular UI pump.
        if (!Read(s_Stop) || !Read(s_Tokens) ||
            static_cast<DWORD>(Read(s_UiThreadId)) != GetCurrentThreadId())
            return;
        Flight flight;
        if (!TryAcquireSRWLockExclusive(&s_ControlLock)) return;
        if (!Read(s_Attaching) && Read(s_Tokens))
        {
            InterlockedIncrement(&s_RemoveRuns);
            RemoveOnUiThread();
        }
        ReleaseSRWLockExclusive(&s_ControlLock);
    }

    bool TryShutdown()
    {
        const HRESULT apartment = RoInitialize(RO_INIT_MULTITHREADED);
        struct BalanceApartment
        {
            bool uninit;

            ~BalanceApartment()
            {
                if (uninit) RoUninitialize();
            }
        } balance{SUCCEEDED(apartment)};
        if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE)
        {
            Diagnose("unload RoInitialize failed", apartment);
            ReportShutdownState("apartment initialization pending");
            return false;
        }
        InterlockedExchange(&s_Stop, 1);
        if (s_ImeInstalled && ImGui::GetCurrentContext())
        {
            if (ImGui::GetPlatformIO().Platform_SetImeDataFn == PlatformIme)
                ImGui::GetPlatformIO().Platform_SetImeDataFn = s_PreviousIme;
            s_ImeInstalled = false;
        }
        InterlockedExchange(&s_Ready, 0);
        const ULONGLONG started = GetTickCount64(), deadline = started + 1500;
        bool requested = false, bootstrapsDisabled = false;
        do
        {
            AcquireSRWLockExclusive(&s_ControlLock);
            ReapAction();
            // Give an existing native UI input tick first chance to remove directly.
            // Fall back to dispatch for idle windows; never queue duplicate actions.
            if (GetTickCount64() - started >= 250 && !Read(s_Attaching) && !s_Action && Read(s_Tokens) && !requested)
                requested = ScheduleRemove();
            const bool idle = !Read(s_Attaching) && !s_Action && !Read(s_Pending) && !Read(s_Tokens);
            if (idle) s_Dispatcher.Reset();
            ReleaseSRWLockExclusive(&s_ControlLock);
            if (idle && !Read(s_DelegateOwners) && !Read(s_InFlight))
            {
                if (!bootstrapsDisabled)
                {
                    // Keep native UI servicing available until every subscription/action
                    // has drained. Verify entry restoration before reporting success.
                    if (!RetainedDetourDisable(&s_RelativeBootstrap))
                    {
                        Diagnose("relative bootstrap detach failed", HRESULT_FROM_WIN32(GetLastError()));
                        ReportShutdownState("bootstrap detach pending");
                        return false;
                    }
                    if (!RetainedDetourDisable(&s_PointerBootstrap))
                    {
                        Diagnose("pointer bootstrap detach failed", HRESULT_FROM_WIN32(GetLastError()));
                        ReportShutdownState("bootstrap detach pending");
                        return false;
                    }
                    InterlockedExchange(&s_Armed, 0);
                    bootstrapsDisabled = true;
                }
                if (Read(s_InFlight))
                {
                    Sleep(1);
                    continue;
                }
                InterlockedExchange(&s_UiThreadId, 0);
                if (MenuSharedState *p = UIMenu::GetMenuSharedState())
                {
                    SharedInput::PublishLeftButton(p, false, false, GetTickCount());
                    HeldOutputs(p, true);
                    CancelCaptures(p);
                }
                ReportShutdownState("native input shutdown complete");
                return true;
            }
            Sleep(1);
        } while (GetTickCount64() < deadline);
        ReportShutdownState("native input shutdown pending; retry remains active");
        SetLastError(ERROR_IO_INCOMPLETE);
        return false; // retain image; retry later
    }
} // namespace NativeMenuInput
