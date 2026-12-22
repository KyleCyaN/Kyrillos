#include "ManualMap.h"
#include "../../Encrypto/src/EncStr.h"
#include "PeView.h"
#include "RemoteExports.h"
#include "ManualMapStub.h"
#include <cstdarg>
#include <cstdio>

#pragma comment(lib, "ntdll.lib")

typedef LONG NTSTATUS;
#ifndef NT_SUCCESS
#define NT_SUCCESS(Status) (((NTSTATUS)(Status)) >= 0)
#endif

using NtCreateThreadEx_t = NTSTATUS(NTAPI *)(PHANDLE, ACCESS_MASK, LPVOID,
                                             HANDLE, LPTHREAD_START_ROUTINE,
                                             LPVOID, ULONG, ULONG_PTR, SIZE_T,
                                             SIZE_T, LPVOID);

#ifdef NDEBUG
#define MM_LOG(...) ((void)0)
#else
static FILE *g_MMLogFile = nullptr;
static int g_MMLogSerial = 0;

static void MM_LOG(const char *fmt, ...)
{
    ++g_MMLogSerial;
    if (!g_MMLogFile)
    {
        CreateDirectoryA("logs", nullptr);
        g_MMLogFile = _fsopen("logs\\map-reports.log", "w", _SH_DENYNO);
        if (g_MMLogFile)
        {
            SYSTEMTIME st;
            GetLocalTime(&st);
            fprintf(g_MMLogFile,
                    "====== Kyrillos ManualMap Log  %04d-%02d-%02d "
                    "%02d:%02d:%02d.%03d ======\n\n",
                    st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                    st.wMilliseconds);
            fflush(g_MMLogFile);
        }
    }
    if (g_MMLogFile)
    {
        SYSTEMTIME st;
        GetLocalTime(&st);
        fprintf(g_MMLogFile, "[%02d:%02d:%02d.%03d] #%-4d ", st.wHour, st.wMinute,
                st.wSecond, st.wMilliseconds, g_MMLogSerial);
        va_list ap;
        va_start(ap, fmt);
        vfprintf(g_MMLogFile, fmt, ap);
        va_end(ap);
        fprintf(g_MMLogFile, "\n");
        fflush(g_MMLogFile);
    }

    char buf[1024];
    va_list ap2;
    va_start(ap2, fmt);
    const int n = vsnprintf(buf, sizeof(buf), fmt, ap2);
    va_end(ap2);
    if (n > 0 && n < static_cast<int>(sizeof(buf)) - 2)
    {
        buf[n] = '\n';
        buf[n + 1] = '\0';
    }
    OutputDebugStringA(buf);
}

#endif // NDEBUG

static void SectionName(const IMAGE_SECTION_HEADER &sec, char name[9])
{
    memcpy(name, sec.Name, 8);
    name[8] = '\0';
}

// All mapper consumers receive the validated view, never a raw PE header.
using mapper_pe::ByteSpan;
using mapper_pe::FileOffset;
using mapper_pe::PeView;
using mapper_pe::RemoteImage;
using mapper_pe::RemoteVa;
using mapper_pe::Rva;

static bool ResolveImportsRemote(HANDLE process, const RemoteImage &remote, const PeView &pe,
                                 mapper_pe::RemoteExports &exports)
{
    std::string currentModule;
    size_t modules = 0, functions = 0;
    const bool ok = pe.visitImports(
        [&](size_t, const std::string &name)
        {
            currentModule = name;
            ++modules;
            return true;
        },
        [&](size_t, size_t, Rva slot, bool ordinal, WORD n, const std::string &name)
        {
            const auto target = exports.resolve(currentModule, name, ordinal ? std::optional<WORD>{n} : std::nullopt);
            if (!target)
            {
                SetLastError(exports.error());
                return false;
            }
            const auto address = remote.address(slot, sizeof(uintptr_t));
            if (!address)
            {
                SetLastError(ERROR_INVALID_ADDRESS);
                return false;
            }
            SIZE_T written = 0;
            if (!WriteProcessMemory(process, reinterpret_cast<void *>(address->value), &target->value,
                                    sizeof(target->value), &written))
                return false;
            if (written != sizeof(target->value))
            {
                SetLastError(ERROR_PARTIAL_COPY);
                return false;
            }
            ++functions;
            return true;
        });
    if (ok)MM_LOG("[MM] ResolveImports: DONE %zu modules %zu functions", modules, functions);
    return ok;
}

static bool ProcessRelocationsRemote(const HANDLE hProcess,
                                     const RemoteImage &remote,
                                     const PeView &pe, const uintptr_t delta)
{
    if (delta == 0)
    {
        MM_LOG("[MM] ProcessRelocations: delta=0 -> no relocation needed");
        return true;
    }
    if (pe.directory(IMAGE_DIRECTORY_ENTRY_BASERELOC).Size == 0)
    {
        MM_LOG("[MM] ProcessRelocations: reloc dir empty -> skip");
        return true;
    }
    mapper_pe::RelocationCounts counts;
    const bool relocated = pe.visitRelocations(
        [&](Rva target)
        {
            const auto address = remote.address(target, sizeof(uint64_t));
            if (!address)
                return false;
            uint64_t originalValue = 0;
            SIZE_T read = 0;
            if (!ReadProcessMemory(hProcess, reinterpret_cast<LPCVOID>(address->value),
                                   &originalValue, sizeof(originalValue), &read))
                return false;
            if (read != sizeof(originalValue))
            {
                SetLastError(ERROR_PARTIAL_COPY);
                return false;
            }
            // PE DIR64 relocation uses unsigned modulo-2^64 arithmetic, including
            // a negative load delta. This is a value adjustment, not pointer
            // addition.
            const uint64_t newValue = originalValue + delta;
            SIZE_T written = 0;
            if (!WriteProcessMemory(hProcess, reinterpret_cast<LPVOID>(address->value),
                                    &newValue, sizeof(newValue), &written))
                return false;
            if (written != sizeof(newValue))
            {
                SetLastError(ERROR_PARTIAL_COPY);
                return false;
            }
            return true;
        },
        counts);
    if (!relocated)
        return false;
    MM_LOG("[MM] ProcessRelocations: DONE  %zu blocks  %zu total entries  %zu "
           "patched (DIR64)",
           counts.blocks, counts.entries, counts.patched);
    return true;
}

// Relocations/import writes may change callback values. Validate the actual
// array that the unchanged remote stub will read before allowing execution.
static bool ValidateRemoteTlsCallbacks(const HANDLE hProcess,
                                       const RemoteImage &remote,
                                       const PeView &pe)
{
    if (!pe.tls().callbacks)
        return true;
    Rva cursor = *pe.tls().callbacks;
    for (;;)
    {
        const auto address = remote.address(cursor, sizeof(uint64_t));
        if (!address)
            return false;
        uint64_t callback = 0;
        SIZE_T read = 0;
        if (!ReadProcessMemory(hProcess, reinterpret_cast<LPCVOID>(address->value),
                               &callback, sizeof(callback), &read) ||
            read != sizeof(callback))
            return false;
        if (callback == 0)
            return true;
        if (callback < remote.base().value ||
            callback - remote.base().value >=
            pe.headers().OptionalHeader.SizeOfImage ||
            sizeof(callback) > UINT32_MAX - cursor.value)
            return false;
        cursor.value += sizeof(callback);
    }
}

static constexpr auto &g_Shellcode = mapper_stub::code;

namespace
{
    // Private controller ownership only. No remote release or retry executor.
    struct ExecutionRecord
    {
        HANDLE process = nullptr, thread = nullptr;
        uintptr_t image = 0, stub = 0, parameters = 0;
        bool reserved = false, published = false;
    };

    struct ExecutionJournal
    {
        SRWLOCK lock = SRWLOCK_INIT;
        ExecutionRecord entries[64]{};

        ~ExecutionJournal()
        {
            for (auto &e: entries)
            {
                if (e.thread)CloseHandle(e.thread);
                if (e.process)CloseHandle(e.process);
            }
        }
    };

    ExecutionJournal executionJournal;

    struct ExecutionReservation
    {
        ExecutionRecord *entry = nullptr;
        bool escaped = false;

        explicit ExecutionReservation(HANDLE process)
        {
            AcquireSRWLockExclusive(&executionJournal.lock);
            // Finalized records only; the duplicated HANDLE identifies the original process instance.
            for (auto &e: executionJournal.entries)
                if (e.reserved && e.published &&
                    WaitForSingleObject(e.process, 0) == WAIT_OBJECT_0)
                {
                    if (e.thread)CloseHandle(e.thread);
                    CloseHandle(e.process);
                    e = {};
                }
            for (auto &e: executionJournal.entries)
                if (!e.reserved)
                {
                    entry = &e;
                    e.reserved = true;
                    break;
                }
            ReleaseSRWLockExclusive(&executionJournal.lock);
            if (!entry)
            {
                SetLastError(ERROR_TOO_MANY_OPEN_FILES);
                return;
            }
            if (!DuplicateHandle(GetCurrentProcess(), process, GetCurrentProcess(), &entry->process, 0,FALSE,
                                 DUPLICATE_SAME_ACCESS))
            {
                const DWORD error = GetLastError();
                AcquireSRWLockExclusive(&executionJournal.lock);
                *entry = {};
                ReleaseSRWLockExclusive(&executionJournal.lock);
                entry = nullptr;
                SetLastError(error);
            }
        }

        ~ExecutionReservation()
        {
            if (entry)
            {
                const DWORD error = GetLastError();
                AcquireSRWLockExclusive(&executionJournal.lock);
                if (!escaped)
                {
                    CloseHandle(entry->process);
                    *entry = {};
                } else entry->published = true; // Never evict a live/unknown execution.
                ReleaseSRWLockExclusive(&executionJournal.lock);
                SetLastError(error);
            }
        }

        // The stub thread completed and was confirmed (phase 7 / entry TRUE / exit
        // TRUE).  The temporary stub code+parameter pages are no longer needed and
        // are freed here; the DLL image is intentionally retained (it stays mapped).
        // Without this the record and stub leak for the whole process lifetime (F08).
        void finalizeSuccess(HANDLE process, uintptr_t stubBase)
        {
            const DWORD error = GetLastError();
            AcquireSRWLockExclusive(&executionJournal.lock);
            if (entry && entry->reserved)
            {
                if (entry->thread)CloseHandle(entry->thread);
                if (entry->process)CloseHandle(entry->process);
                *entry = {};
                escaped = false; // Completed: no live/unknown execution remains for this record.
            }
            ReleaseSRWLockExclusive(&executionJournal.lock);
            // Free the temporary stub allocation in the target; never the DLL image.
            if (stubBase)VirtualFreeEx(process, reinterpret_cast<void *>(stubBase), 0,MEM_RELEASE);
            SetLastError(error);
        }
    };
}

ManualMapResult ManualMapDll(HANDLE hProcess,
                             const std::vector<uint8_t> &dllBytes,
                             void *preferredBase)
{
    ManualMapResult result = {};

    MM_LOG("ManualMapDll  BEGIN  dllSize=%zu", dllBytes.size());

    auto pe = PeView::parse(ByteSpan{dllBytes.data(), dllBytes.size()});
    if (!pe)
    {
        MM_LOG("ManualMapDll: FAIL -- invalid or out-of-range PE");
        return result;
    }

    // Preserve the normal validation diagnostics for existing log consumers.
    MM_LOG("[MM] IsValidPE: NT signature OK");
    MM_LOG("[MM] IsValidPE: PASS");
    mapper_pe::RemoteExports exports(hProcess);
    if (!exports.initialize())
    {
        SetLastError(exports.error());
        return result;
    }
    ExecutionReservation execution(hProcess);
    if (!execution.entry)return result;
    const auto *nt = &pe->headers();
    const SIZE_T imageSize = nt->OptionalHeader.SizeOfImage;
    const DWORD entryRva = nt->OptionalHeader.AddressOfEntryPoint;

    auto remoteBase = static_cast<uint8_t *>(VirtualAllocEx(
        hProcess,
        preferredBase ? reinterpret_cast<LPVOID>(preferredBase) : nullptr,
        imageSize, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));

    if (!remoteBase)
    {
        MM_LOG("ManualMapDll: VirtualAllocEx FAILED  size=0x%zX  (err=%lu)",
               imageSize, GetLastError());
        return result;
    }

    const auto remote = RemoteImage::create(
        RemoteVa{reinterpret_cast<uintptr_t>(remoteBase)}, imageSize);
    if (!remote)
    {
        VirtualFreeEx(hProcess, remoteBase, 0, MEM_RELEASE);
        return result;
    }

    const uintptr_t delta =
            reinterpret_cast<uintptr_t>(remoteBase) - nt->OptionalHeader.ImageBase;

    MM_LOG("ManualMapDll: VirtualAllocEx OK");

    SIZE_T written = 0;
    const auto headerBytes =
            pe->fileSpan(FileOffset{0}, nt->OptionalHeader.SizeOfHeaders);
    const auto headerAddress =
            remote->address(Rva{0}, nt->OptionalHeader.SizeOfHeaders);
    if (!headerBytes || !headerAddress)
    {
        VirtualFreeEx(hProcess, remoteBase, 0, MEM_RELEASE);
        return result;
    }
    if (!WriteProcessMemory(hProcess, reinterpret_cast<LPVOID>(headerAddress->value), headerBytes->data,
                            headerBytes->size, &written) || written != headerBytes->size)
    {
        const DWORD error = GetLastError();
        VirtualFreeEx(hProcess, remoteBase, 0,MEM_RELEASE);
        SetLastError(error ? error : ERROR_PARTIAL_COPY);
        return result;
    }
    MM_LOG("ManualMapDll: headers written  %zu bytes", written);

    const auto &sectionHeader = pe->sections();
    int sectionsWritten = 0;

    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i)
    {
        char secNameBuf[9];
        SectionName(sectionHeader[i], secNameBuf);
        const char *name = secNameBuf;

        if (sectionHeader[i].SizeOfRawData == 0)
        {
            MM_LOG("ManualMapDll: section[%d] \"%s\"  SKIP (SizeOfRawData=0)", i,
                   name);
            continue;
        }

        const auto source =
                pe->fileSpan(FileOffset{sectionHeader[i].PointerToRawData},
                             sectionHeader[i].SizeOfRawData);
        const auto destination = remote->address(
            Rva{sectionHeader[i].VirtualAddress}, sectionHeader[i].SizeOfRawData);
        if (!source || !destination)
        {
            VirtualFreeEx(hProcess, remoteBase, 0, MEM_RELEASE);
            return result;
        }
        if (!WriteProcessMemory(hProcess, reinterpret_cast<LPVOID>(destination->value), source->data, source->size,
                                &written) || written != source->size)
        {
            const DWORD error = GetLastError();
            VirtualFreeEx(hProcess, remoteBase, 0,MEM_RELEASE);
            SetLastError(error ? error : ERROR_PARTIAL_COPY);
            return result;
        }
        ++sectionsWritten;
        MM_LOG("ManualMapDll: section[%d] \"%s\"  written %zu bytes", i, name,
               written);
    }
    MM_LOG("ManualMapDll: %d/%d sections written", sectionsWritten,
           nt->FileHeader.NumberOfSections);

    if (!ProcessRelocationsRemote(hProcess, *remote, *pe, delta))
    {
        MM_LOG("ManualMapDll: ProcessRelocationsRemote FAILED -> rollback");
        VirtualFreeEx(hProcess, remoteBase, 0, MEM_RELEASE);
        return result;
    }

    if (!ResolveImportsRemote(hProcess, *remote, *pe, exports))
    {
        MM_LOG("ManualMapDll: ResolveImportsRemote FAILED -> rollback");
        VirtualFreeEx(hProcess, remoteBase, 0, MEM_RELEASE);
        return result;
    }

    // DLL SEH requires its image-relative .pdata to be registered by the DLL.
    const bool hasTls = pe->tls().present;
    if (!ValidateRemoteTlsCallbacks(hProcess, *remote, *pe))
    {
        MM_LOG("[MM] TLS: callback array outside mapped image -> rollback");
        VirtualFreeEx(hProcess, remoteBase, 0, MEM_RELEASE);
        return result;
    }

    mapper_stub::Parameters stubParameters{};
    stubParameters.hasTls = hasTls ? 1 : 0;

    if (hasTls)
    {
        auto assignApi = [&](uint64_t &value, const char *name)
        {
            auto address = exports.resolve("kernel32.dll", name);
            if (!address)
            {
                SetLastError(exports.error());
                return false;
            }
            value = address->value;
            return true;
        };
        if (!assignApi(stubParameters.tlsAlloc, "TlsAlloc") ||
            !assignApi(stubParameters.getProcessHeap, "GetProcessHeap") ||
            !assignApi(stubParameters.heapAlloc, "HeapAlloc") ||
            !assignApi(stubParameters.tlsSetValue, "TlsSetValue"))
        {
            const DWORD error = GetLastError();
            VirtualFreeEx(hProcess, remoteBase, 0,MEM_RELEASE);
            SetLastError(error);
            return result;
        }
        const auto &tls = pe->tls();
        auto assignRemote = [&](uint64_t &value, Rva rva, size_t length)
        {
            const auto address = remote->address(rva, length);
            if (!address)
                return false;
            value = address->value;
            return true;
        };
        if (!assignRemote(stubParameters.addressOfIndex, tls.index, sizeof(DWORD)) ||
            (tls.start &&
             !assignRemote(stubParameters.templateStart, *tls.start, tls.templateSize)) ||
            (tls.end && !assignRemote(stubParameters.templateEnd, *tls.end, 0)) ||
            (tls.callbacks &&
             !assignRemote(stubParameters.callbacks, *tls.callbacks, sizeof(uint64_t))))
        {
            VirtualFreeEx(hProcess, remoteBase, 0, MEM_RELEASE);
            return result;
        }
        stubParameters.zeroFill = tls.directory.SizeOfZeroFill;
        MM_LOG("[MM] TLS: resolved TlsAlloc/GetProcessHeap/HeapAlloc/TlsSetValue");
    } else
    {
        MM_LOG("[MM] TLS: no TLS directory -> skipping TLS init");
    }

    if (hasTls)
    {
        const auto freeAddress = exports.resolve("kernel32.dll", "HeapFree");
        if (!freeAddress)
        {
            const DWORD error = exports.error();
            VirtualFreeEx(hProcess, remoteBase, 0,MEM_RELEASE);
            SetLastError(error);
            return result;
        }
        stubParameters.heapFree = freeAddress->value;
    }
    stubParameters.module = remote->base().value;
    const auto entry = remote->address(Rva{entryRva}, 1);
    if (!entry)
    {
        VirtualFreeEx(hProcess, remoteBase, 0, MEM_RELEASE);
        return result;
    }
    const uint64_t entryAddr = entry->value;

    stubParameters.entryPoint = entryAddr;
    // hasTls controls the assembled branch; code bytes no longer need patching.
    if (!hasTls)
        MM_LOG("ManualMapDll: shellcode TLS-init SKIPPED (no TLS directory)");

    SYSTEM_INFO systemInfo{};
    GetSystemInfo(&systemInfo);
    const auto stubLayout =
            mapper_stub::Layout::create(sizeof(g_Shellcode), systemInfo.dwPageSize);
    if (!stubLayout)
    {
        VirtualFreeEx(hProcess, remoteBase, 0, MEM_RELEASE);
        return result;
    }

    MM_LOG("ManualMapDll: shellcode patched  TlsAlloc=%s  size=%zu",
           hasTls ? "yes" : "no", sizeof(g_Shellcode));

    const auto scRemote = static_cast<uint8_t *>(
        VirtualAllocEx(hProcess, nullptr, stubLayout->allocationSize,
                       MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));

    if (!scRemote)
    {
        const DWORD error = GetLastError();
        VirtualFreeEx(hProcess, remoteBase, 0,MEM_RELEASE);
        SetLastError(error);
        return result;
    }
    {
        const auto parameterAddress = stubLayout->parameterAddress(reinterpret_cast<uintptr_t>(scRemote));
        auto failBeforeExecution = [&](DWORD error)
        {
            VirtualFreeEx(hProcess, scRemote, 0,MEM_RELEASE);
            VirtualFreeEx(hProcess, remoteBase, 0,MEM_RELEASE);
            SetLastError(error ? error : ERROR_PARTIAL_COPY);
            return result;
        };
        if (!parameterAddress)return failBeforeExecution(ERROR_ARITHMETIC_OVERFLOW);
        if (!WriteProcessMemory(hProcess, scRemote, g_Shellcode, sizeof(g_Shellcode), &written))
            return
                    failBeforeExecution(GetLastError());
        if (written != sizeof(g_Shellcode))return failBeforeExecution(ERROR_PARTIAL_COPY);
        if (!WriteProcessMemory(hProcess, reinterpret_cast<void *>(*parameterAddress), &stubParameters,
                                sizeof(stubParameters), &written))
            return failBeforeExecution(GetLastError());
        if (written != sizeof(stubParameters))return failBeforeExecution(ERROR_PARTIAL_COPY);
        DWORD oldProt = 0;
        if (!VirtualProtectEx(hProcess, scRemote, sizeof(g_Shellcode),PAGE_EXECUTE_READ, &oldProt))
            return
                    failBeforeExecution(GetLastError());
        if (!FlushInstructionCache(hProcess, scRemote, sizeof(g_Shellcode)))return failBeforeExecution(GetLastError());
        // ── Restore DLL section protections BEFORE running DllMain ─────────
        // The whole image is allocated PAGE_EXECUTE_READWRITE above so that
        // ProcessRelocationsRemote / ResolveImportsRemote can write.  If DllMain
        // runs while the sections are still RWX, the Windows Shim Engine
        // (apphelp.dll) treats them as a suspicious executable-heap and, on the
        // FIRST injection after boot, walks them — touching not-yet-initialized
        // game objects along the way and faulting (empty vtable -> call 0 ->
        // RIP=0).  Restoring the real per-section protections before DllMain runs
        // makes the mapped image look like a normally loaded module, so the shim
        // engine leaves it alone.  Relocations and imports are already resolved at
        // this point, and DllMain only reads .rdata/.pdata and writes .data — all
        // still permitted under the restored protections.
        MM_LOG("ManualMapDll: restoring section protections...");
        for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i)
        {
            DWORD prot = PAGE_READWRITE;

            if (const DWORD characteristics = sectionHeader[i].Characteristics;
                characteristics & IMAGE_SCN_MEM_EXECUTE)
            {
                prot = (characteristics & IMAGE_SCN_MEM_WRITE)
                           ? PAGE_EXECUTE_READWRITE
                           : PAGE_EXECUTE_READ;
            } else if (characteristics & IMAGE_SCN_MEM_READ)
            {
                prot = (characteristics & IMAGE_SCN_MEM_WRITE)
                           ? PAGE_READWRITE
                           : PAGE_READONLY;
            }

            if (sectionHeader[i].Misc.VirtualSize == 0)continue;
            const auto address = remote->address(Rva{sectionHeader[i].VirtualAddress},
                                                 sectionHeader[i].Misc.VirtualSize);
            if (!address)
            {
                VirtualFreeEx(hProcess, scRemote, 0, MEM_RELEASE);
                VirtualFreeEx(hProcess, remoteBase, 0, MEM_RELEASE);
                return result;
            }
            DWORD old = 0;
            if (!VirtualProtectEx(hProcess, reinterpret_cast<void *>(address->value),
                                  sectionHeader[i].Misc.VirtualSize, prot, &old))
                return failBeforeExecution(GetLastError());
        }

        // ── Final page-protection verification (F10) ──
        // VirtualProtectEx can report success without the protection actually
        // taking effect (e.g. page-attribute races or a hostile target).  Walk the
        // mapped sections with VirtualQueryEx and fail the mapping if any
        // executable region is still writable (RWX) — that is exactly the layout
        // the shim engine flags as suspicious.  A verified non-RWX image also
        // proves the earlier restore loop did not silently no-op.
        for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i)
        {
            if (sectionHeader[i].Misc.VirtualSize == 0)
                continue;
            if (!(sectionHeader[i].Characteristics & IMAGE_SCN_MEM_EXECUTE))
                continue;
            const auto address = remote->address(Rva{sectionHeader[i].VirtualAddress},
                                                 sectionHeader[i].Misc.VirtualSize);
            if (!address)
                return failBeforeExecution(ERROR_INVALID_ADDRESS);
            MEMORY_BASIC_INFORMATION mbi{};
            if (!VirtualQueryEx(hProcess, reinterpret_cast<LPCVOID>(address->value),
                                &mbi, sizeof(mbi)) ||
                mbi.State != MEM_COMMIT)
            {
                MM_LOG("ManualMapDll: section %d protection verify FAILED -> rollback",
                       i);
                return failBeforeExecution(ERROR_INVALID_ADDRESS);
            }
            const DWORD p = mbi.Protect & 0xFF;
            if (p == PAGE_EXECUTE_READWRITE || p == PAGE_EXECUTE_WRITECOPY)
            {
                MM_LOG("ManualMapDll: section %d still RWX (prot=0x%lX) -> rollback", i,
                       p);
                return failBeforeExecution(ERROR_INVALID_ADDRESS);
            }
        }
        MM_LOG("ManualMapDll: final page protections verified (no RWX)");

        if (!exports.revalidate())return failBeforeExecution(exports.error());
        HANDLE hThread = nullptr;
        static auto pNtCreateThreadEx =
                reinterpret_cast<NtCreateThreadEx_t>(GetProcAddress(
                    GetModuleHandleW(L"ntdll.dll"), EncStr("NtCreateThreadEx")));

        if (pNtCreateThreadEx)
        {
            MM_LOG("ManualMapDll: using NtCreateThreadEx");
            const NTSTATUS st =
                    pNtCreateThreadEx(&hThread, THREAD_ALL_ACCESS, nullptr, hProcess,
                                      reinterpret_cast<LPTHREAD_START_ROUTINE>(scRemote),
                                      reinterpret_cast<LPVOID>(*parameterAddress),
                                      0, 0, 0, 0, nullptr);
            MM_LOG("ManualMapDll: NtCreateThreadEx -> status=0x%lX",
                   static_cast<unsigned long>(st));
            if (!NT_SUCCESS(st))
            {
                SetLastError(ERROR_GEN_FAILURE);
                hThread = nullptr;
            }
        } else
        {
            MM_LOG("ManualMapDll: NtCreateThreadEx not found -> fallback to "
                "CreateRemoteThread");
            hThread =
                    CreateRemoteThread(hProcess, nullptr, 0,
                                       reinterpret_cast<LPTHREAD_START_ROUTINE>(scRemote),
                                       reinterpret_cast<LPVOID>(*parameterAddress),
                                       0, nullptr);
            MM_LOG("ManualMapDll: CreateRemoteThread -> err=%lu", GetLastError());
        }

        if (!hThread)return failBeforeExecution(GetLastError() ? GetLastError() : ERROR_GEN_FAILURE);
        // From here execution may have escaped into DLL-created workers/callbacks.
        // Record the allocation identity on failure; neither image nor stub is freed.
        result.imageBase = reinterpret_cast<uintptr_t>(remoteBase);
        result.entryPoint = entryAddr;
        result.imageSize = imageSize;
        execution.entry->thread = hThread;
        execution.entry->image = result.imageBase;
        execution.entry->stub = reinterpret_cast<uintptr_t>(scRemote);
        execution.entry->parameters = *parameterAddress;
        execution.escaped = true;
        const DWORD wait = WaitForSingleObject(hThread, 15000);
        const DWORD waitError = wait == WAIT_FAILED ? GetLastError() : ERROR_IO_INCOMPLETE;
        MM_LOG("ManualMapDll: wait=0x%lX; resources retained", wait);
        if (wait != WAIT_OBJECT_0)
        {
            // ── Recovery probe (F09, diagnostic) ──
            // The thread did not signal within budget.  Read the stub's phase to
            // classify the state: PHASE_COMPLETE (7) means the entry already ran and
            // only the thread's final epilogue may remain; a lower phase means the
            // stub is genuinely stuck.  The image and stub are still retained (the
            // epilogue may still be executing), but the classification is logged so a
            // later caller can distinguish "finished" from "hung" and reclaim.
            mapper_stub::Parameters probe{};
            SIZE_T probeRead = 0;
            const bool probed = ReadProcessMemory(hProcess, reinterpret_cast<void *>(*parameterAddress),
                                                  &probe, sizeof(probe), &probeRead) && probeRead == sizeof(probe);
            MM_LOG("ManualMapDll: timeout classification phase=%u %s",
                   probed ? probe.phase : 0xFFFFFFFFu,
                   probed && probe.phase == mapper_stub::PHASE_COMPLETE
                       ? "(COMPLETE)"
                       : probed
                             ? "(IN-FLIGHT)"
                             : "(UNREADABLE)");
            SetLastError(waitError);
            return result;
        }
        DWORD exit = 0;
        if (!GetExitCodeThread(hThread, &exit))return result;
        mapper_stub::Parameters completed{};
        SIZE_T read = 0;
        if (!ReadProcessMemory(hProcess, reinterpret_cast<void *>(*parameterAddress), &completed, sizeof(completed),
                               &read))
            return result;
        if (read != sizeof(completed))
        {
            SetLastError(ERROR_PARTIAL_COPY);
            return result;
        }
        MM_LOG("ManualMapDll: completion phase=%u entry=%u thread=%lu; resources retained", completed.phase,
               completed.entryResult, exit);
        if (completed.phase != 7 || completed.entryResult != TRUE || exit != TRUE)
        {
            SetLastError(ERROR_DLL_INIT_FAILED);
            return result;
        }
        // Stub has fully completed; reclaim its temporary code+parameter pages and
        // the execution record now (F08).  The DLL image itself is retained.
        execution.finalizeSuccess(hProcess, reinterpret_cast<uintptr_t>(scRemote));
    }

    result.success = true;
    result.imageBase = reinterpret_cast<uintptr_t>(remoteBase);
    result.entryPoint = entryAddr;
    result.imageSize = imageSize;

    MM_LOG("ManualMapDll: SUCCESS");
    return result;
}

bool ManualUnmapDll(HANDLE hProcess, uintptr_t dllBase, SIZE_T dllSize)
{
    MM_LOG("ManualUnmapDll: size=0x%zX", dllSize);

    if (!dllBase || !dllSize)
    {
        MM_LOG("ManualUnmapDll: FAIL -- null base or zero size");
        return false;
    }

    const BOOL ok = VirtualFreeEx(hProcess, reinterpret_cast<LPVOID>(dllBase), 0,
                                  MEM_RELEASE);
    if (ok)
    {
        MM_LOG("ManualUnmapDll: VirtualFreeEx SUCCESS");
    } else
    {
        MM_LOG("ManualUnmapDll: VirtualFreeEx FAILED  (err=%lu)", GetLastError());
    }
    return ok != 0;
}
