#pragma once
#include "ExportView.h"
#include <winternl.h>
#include <cwctype>
#include <unordered_set>

namespace mapper_pe
{
    // Scoped observation only: module identity is rechecked, never pinned. The
    // borrowed process handle must stay open for the entire resolver lifetime.
    class RemoteExports
    {
    public:
        struct ModuleIdentity
        {
            RemoteVa base;
            size_t imageSize;
            DWORD timestamp;
            IMAGE_DATA_DIRECTORY exports;
            std::wstring name, fullPath;
        };

        struct ProcessIdentity
        {
            DWORD pid;
            FILETIME created;
        };

        ProcessIdentity processIdentity() const
        {
            return identity_;
        }

        RemoteExports(const RemoteExports &) = delete;

        RemoteExports &operator=(const RemoteExports &) = delete;

        std::vector<ModuleIdentity> usedModules() const
        {
            std::vector<ModuleIdentity> result;
            for (const auto &m: modules_)
                if (m.size)
                    result.push_back({RemoteVa{m.base}, m.size, m.timestamp, m.exports, m.name, m.fullPath});
            return result;
        }

        explicit RemoteExports(HANDLE process) : process_(process)
        {
        }

        DWORD error() const
        {
            return error_ ? error_ : ERROR_PROC_NOT_FOUND;
        }

        bool initialize()
        {
            modules_.clear();
            error_ = 0;
            peb_ = 0;
            const DWORD wait = WaitForSingleObject(process_, 0);
            if (wait != WAIT_TIMEOUT)
            {
                error_ = wait == WAIT_FAILED ? GetLastError() : ERROR_PROCESS_ABORTED;
                return false;
            }
            FILETIME exited{}, kernel{}, user{};
            identity_.pid = GetProcessId(process_);
            if (!identity_.pid || !GetProcessTimes(process_, &identity_.created,
                                                   &exited, &kernel, &user))
            {
                error_ = GetLastError();
                return false;
            }
            using Architecture = BOOL(WINAPI *)(HANDLE, USHORT *, USHORT *);
            auto architecture = reinterpret_cast<Architecture>(GetProcAddress(
                GetModuleHandleW(L"kernel32.dll"), "IsWow64Process2"));
            if (architecture)
            {
                USHORT processMachine = 0, nativeMachine = 0;
                if (!architecture(process_, &processMachine, &nativeMachine))
                {
                    error_ = GetLastError();
                    return false;
                }
                if (processMachine != IMAGE_FILE_MACHINE_AMD64 &&
                    !(processMachine == IMAGE_FILE_MACHINE_UNKNOWN && nativeMachine == IMAGE_FILE_MACHINE_AMD64))
                {
                    error_ = ERROR_BAD_EXE_FORMAT;
                    return false;
                }
            } else
            {
                BOOL wow64 = FALSE;
                if (!IsWow64Process(process_, &wow64))
                {
                    error_ = GetLastError();
                    return false;
                }
                if (wow64)
                {
                    error_ = ERROR_BAD_EXE_FORMAT;
                    return false;
                }
            }
            using Query = NTSTATUS(NTAPI *)(HANDLE, PROCESSINFOCLASS, PVOID, ULONG, PULONG);
            auto query = reinterpret_cast<Query>(GetProcAddress(
                GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess"));
            PROCESS_BASIC_INFORMATION info{};
            if (!query || query(process_, ProcessBasicInformation, &info, sizeof(info),
                                nullptr) < 0)
            {
                error_ = ERROR_INVALID_HANDLE;
                return false;
            }
            peb_ = reinterpret_cast<uintptr_t>(info.PebBaseAddress);
            PEB peb{};
            PEB_LDR_DATA ldr{};
            if (!read(peb_, &peb, sizeof(peb)) ||
                !read(reinterpret_cast<uintptr_t>(peb.Ldr), &ldr, sizeof(ldr)))
                return false;
            const uintptr_t ldrAddress = reinterpret_cast<uintptr_t>(peb.Ldr);
            if (offsetof(PEB_LDR_DATA, InMemoryOrderModuleList) > UINTPTR_MAX - ldrAddress)
            {
                error_ = ERROR_ARITHMETIC_OVERFLOW;
                return false;
            }
            const uintptr_t head = ldrAddress + offsetof(PEB_LDR_DATA, InMemoryOrderModuleList);
            uintptr_t node = reinterpret_cast<uintptr_t>(ldr.InMemoryOrderModuleList.Flink);
            std::unordered_set<uintptr_t> seen;
            while (node != head)
            {
                // Cycles/loader mutation fail closed; no Toolhelp module snapshot.
                if (node < offsetof(LDR_DATA_TABLE_ENTRY, InMemoryOrderLinks) ||
                    seen.size() >= 4096 || !seen.insert(node).second)
                {
                    error_ = ERROR_BAD_EXE_FORMAT;
                    return false;
                }
                LDR_DATA_TABLE_ENTRY entry{};
                if (!read(node - offsetof(LDR_DATA_TABLE_ENTRY, InMemoryOrderLinks),
                          &entry, sizeof(entry)))
                    return false;
                const auto &name = entry.FullDllName;
                if (name.Length % sizeof(wchar_t) || name.Length > name.MaximumLength)
                {
                    error_ = ERROR_BAD_EXE_FORMAT;
                    return false;
                }
                std::wstring path(name.Length / sizeof(wchar_t), L'\0');
                if (name.Length && !read(reinterpret_cast<uintptr_t>(name.Buffer),
                                         path.data(), name.Length))
                    return false;
                if (entry.DllBase)
                {
                    Module module{};
                    module.base = reinterpret_cast<uintptr_t>(entry.DllBase);
                    module.fullPath = path;
                    for (auto &c: module.fullPath) c = static_cast<wchar_t>(std::towlower(c));
                    module.name = normalize(path);
                    modules_.push_back(std::move(module));
                }
                node = reinterpret_cast<uintptr_t>(entry.InMemoryOrderLinks.Flink);
            }
            return true;
        }

        std::optional<RemoteVa> resolve(const std::string &module,
                                        const std::string &symbol,
                                        std::optional<WORD> ordinal = {})
        {
            error_ = 0;
            std::unordered_set<std::wstring> visited;
            return resolveImpl(widen(module), symbol, ordinal, L"kyrillos.dll", visited, 0);
        }

        bool revalidate()
        {
            // A fresh loader snapshot must still contain every module actually used
            // in this transaction at the recorded base and with the same PE identity.
            RemoteExports current(process_);
            if (!current.initialize())
            {
                error_ = current.error();
                return false;
            }
            if (current.identity_.pid != identity_.pid ||
                CompareFileTime(&current.identity_.created, &identity_.created) != 0)
            {
                error_ = ERROR_INVALID_HANDLE;
                return false;
            }
            for (const auto &module: modules_)
            {
                if (!module.size) continue;
                auto actual = std::find_if(current.modules_.begin(), current.modules_.end(),
                                           [&](const Module &value)
                                           {
                                               return value.name == module.name && value.fullPath == module.fullPath &&
                                                      value.base == module.base;
                                           });
                if (actual == current.modules_.end() || !current.headers(*actual) ||
                    actual->size != module.size || actual->timestamp != module.timestamp ||
                    actual->exports.VirtualAddress != module.exports.VirtualAddress ||
                    actual->exports.Size != module.exports.Size)
                {
                    error_ = ERROR_INVALID_ADDRESS;
                    return false;
                }
            }
            return true;
        }

    private:
        struct Module
        {
            uintptr_t base = 0;
            size_t size = 0;
            DWORD timestamp = 0;
            IMAGE_DATA_DIRECTORY exports{};
            std::wstring name, fullPath;
        };

        static std::wstring widen(const std::string &value)
        {
            return std::wstring(value.begin(), value.end());
        }

        static std::wstring normalize(std::wstring value)
        {
            const auto slash = value.find_last_of(L"/\\");
            if (slash != std::wstring::npos) value.erase(0, slash + 1);
            for (auto &c: value) c = static_cast<wchar_t>(std::towlower(c));
            if (!value.ends_with(L".dll")) value += L".dll";
            return value;
        }

        bool read(uintptr_t address, void *out, size_t size)
        {
            if (size > UINTPTR_MAX - address)
            {
                error_ = ERROR_ARITHMETIC_OVERFLOW;
                return false;
            }
            SIZE_T transferred = 0;
            const BOOL ok = ReadProcessMemory(process_, reinterpret_cast<LPCVOID>(address),
                                              out, size, &transferred);
            const DWORD error = ok ? ERROR_PARTIAL_COPY : GetLastError();
            if (!ok || transferred != size)
            {
                error_ = error ? error : ERROR_PARTIAL_COPY;
                return false;
            }
            return true;
        }

        bool headers(Module &module)
        {
            MEMORY_BASIC_INFORMATION region{};
            if (!VirtualQueryEx(process_, reinterpret_cast<LPCVOID>(module.base),
                                &region, sizeof(region)) ||
                region.State != MEM_COMMIT ||
                (region.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
            {
                error_ = ERROR_INVALID_ADDRESS;
                return false;
            }
            const auto regionBase = reinterpret_cast<uintptr_t>(region.BaseAddress);
            if (module.base < regionBase || module.base - regionBase > region.RegionSize)
                return false;
            const size_t available = region.RegionSize - (module.base - regionBase);
            IMAGE_DOS_HEADER dos{};
            if (sizeof(dos) > available || !read(module.base, &dos, sizeof(dos)) ||
                dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0)
                return false;
            const size_t ntOffset = static_cast<size_t>(dos.e_lfanew);
            IMAGE_NT_HEADERS64 nt{};
            if (ntOffset > available || sizeof(nt) > available - ntOffset ||
                ntOffset > UINTPTR_MAX - module.base ||
                !read(module.base + ntOffset, &nt, sizeof(nt)) ||
                nt.Signature != IMAGE_NT_SIGNATURE ||
                nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
                nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
                nt.FileHeader.SizeOfOptionalHeader < offsetof(IMAGE_OPTIONAL_HEADER64, DataDirectory) + sizeof(
                    IMAGE_DATA_DIRECTORY) ||
                nt.OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_EXPORT ||
                !RemoteImage::create(RemoteVa{module.base}, nt.OptionalHeader.SizeOfImage))
            {
                error_ = ERROR_BAD_EXE_FORMAT;
                return false;
            }
            module.size = nt.OptionalHeader.SizeOfImage;
            module.timestamp = nt.FileHeader.TimeDateStamp;
            module.exports = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
            return true;
        }

        std::optional<std::wstring> apiSet(std::wstring contract,
                                           const std::wstring &parent)
        {
            // Windows x64 API-set namespace v6. Resolve using the target PEB, never
            // the injector's API-set or a local LoadLibrary/GetProcAddress fallback.
            struct Header
            {
                DWORD version, size, flags, count, entries, hash, factor;
            };
            struct Entry
            {
                DWORD flags, name, length, hashedLength, values, count;
            };
            struct Value
            {
                DWORD flags, alias, aliasLength, host, hostLength;
            };
            uintptr_t map = 0;
            Header header{};
            if (0x68 > UINTPTR_MAX - peb_ ||
                !read(peb_ + 0x68, &map, sizeof(map)) ||
                !read(map, &header, sizeof(header)) || header.version != 6 ||
                header.size < sizeof(header) || header.size > 16 * 1024 * 1024)
            {
                error_ = ERROR_NOT_SUPPORTED;
                return std::nullopt;
            }
            std::vector<uint8_t> bytes(header.size);
            if (!read(map, bytes.data(), bytes.size())) return std::nullopt;
            ByteSpan span{bytes.data(), bytes.size()};
            if (header.entries > span.size ||
                header.count > (span.size - header.entries) / sizeof(Entry))
                return std::nullopt;
            if (contract.ends_with(L".dll")) contract.resize(contract.size() - 4);
            const auto revision = contract.find_last_of(L'-');
            if (revision == std::wstring::npos || revision + 1 == contract.size())
                return std::nullopt;
            for (size_t i = revision + 1; i < contract.size(); ++i)
                if (contract[i] < L'0' || contract[i] > L'9') return std::nullopt;
            auto string = [&](DWORD offset, DWORD length) -> std::optional<std::wstring>
            {
                auto data = span.subspan(FileOffset{offset}, length);
                if (!data || length % sizeof(wchar_t)) return std::nullopt;
                std::wstring text(length / sizeof(wchar_t), L'\0');
                if (length) memcpy(text.data(), data->data, length);
                for (auto &c: text) c = static_cast<wchar_t>(std::towlower(c));
                return text;
            };
            for (DWORD i = 0; i < header.count; ++i)
            {
                Entry entry{};
                if (!span.read(FileOffset{header.entries + size_t{i} * sizeof(Entry)}, entry))
                    return std::nullopt;
                auto name = string(entry.name, entry.length);
                if (!name) return std::nullopt;
                if (entry.hashedLength > entry.length || entry.hashedLength % sizeof(wchar_t))
                    return std::nullopt;
                // The v6 lookup key excludes the final contract revision. The target
                // namespace may expose a newer revision of the same contract family.
                if (*name != contract &&
                    (entry.hashedLength / sizeof(wchar_t) != revision ||
                     name->compare(0, revision, contract, 0, revision) != 0))
                    continue;
                if (entry.values > span.size ||
                    entry.count > (span.size - entry.values) / sizeof(Value))
                    return std::nullopt;
                std::optional<std::wstring> fallback;
                for (DWORD j = 0; j < entry.count; ++j)
                {
                    Value value{};
                    if (!span.read(FileOffset{entry.values + size_t{j} * sizeof(Value)}, value))
                        return std::nullopt;
                    auto alias = string(value.alias, value.aliasLength);
                    auto host = string(value.host, value.hostLength);
                    if (!alias || !host || host->empty()) return std::nullopt;
                    if (value.aliasLength && normalize(*alias) == normalize(parent))
                        return normalize(*host);
                    if (!value.aliasLength) fallback = normalize(*host);
                }
                return fallback;
            }
            return std::nullopt;
        }

        std::optional<RemoteVa> resolveImpl(std::wstring name,
                                            const std::string &symbol, std::optional<WORD> ordinal,
                                            const std::wstring &parent, std::unordered_set<std::wstring> &visited,
                                            unsigned depth)
        {
            if (depth >= 32)
            {
                error_ = ERROR_BAD_EXE_FORMAT;
                return std::nullopt;
            }
            name = normalize(std::move(name));
            if (name.starts_with(L"api-") || name.starts_with(L"ext-"))
            {
                auto host = apiSet(name, parent);
                if (!host) return std::nullopt;
                name = *host;
            }
            const auto key = name + L"!" + (ordinal ? L"#" + std::to_wstring(*ordinal) : widen(symbol));
            if (!visited.insert(key).second)
            {
                error_ = ERROR_BAD_EXE_FORMAT;
                return std::nullopt;
            }
            auto module = std::find_if(modules_.begin(), modules_.end(),
                                       [&](const Module &m)
                                       {
                                           return m.name == name;
                                       });
            if (module == modules_.end())
            {
                error_ = ERROR_MOD_NOT_FOUND;
                return std::nullopt;
            }
            if (module->size == 0 && !headers(*module)) return std::nullopt;
            Module actual = *module;
            if (!headers(actual) || actual.size != module->size ||
                actual.timestamp != module->timestamp ||
                actual.exports.VirtualAddress != module->exports.VirtualAddress ||
                actual.exports.Size != module->exports.Size)
            {
                error_ = ERROR_INVALID_ADDRESS;
                return std::nullopt;
            }
            const auto image = RemoteImage::create(RemoteVa{module->base}, module->size);
            ExportView exports(module->size, module->exports,
                               [&](Rva rva, void *out, size_t bytes)
                               {
                                   auto va = image->address(rva, bytes);
                                   return va && read(va->value, out, bytes);
                               });
            auto target = exports.find(symbol, ordinal);
            if (!target) return std::nullopt;
            if (!target->forwarder.empty())
            {
                const auto separator = target->forwarder.find_last_of('.');
                if (separator == std::string::npos || separator == 0 ||
                    separator + 1 == target->forwarder.size())
                    return std::nullopt;
                const auto function = target->forwarder.substr(separator + 1);
                std::optional<WORD> forwardedOrdinal;
                if (function[0] == '#')
                {
                    uint32_t value = 0;
                    if (function.size() == 1) return std::nullopt;
                    for (size_t i = 1; i < function.size(); ++i)
                    {
                        if (function[i] < '0' || function[i] > '9' ||
                            value > (UINT16_MAX - uint32_t(function[i] - '0')) / 10)
                            return std::nullopt;
                        value = value * 10 + uint32_t(function[i] - '0');
                    }
                    forwardedOrdinal = static_cast<WORD>(value);
                }
                return resolveImpl(widen(target->forwarder.substr(0, separator)), function,
                                   forwardedOrdinal, name, visited, depth + 1);
            }
            // Revalidate identity after reading the export, too. This is a scoped
            // snapshot, not an indefinitely reusable module-base cache.
            actual = *module;
            if (!headers(actual) || actual.size != module->size ||
                actual.timestamp != module->timestamp)
                return std::nullopt;
            return image->address(target->rva, 1);
        }

        HANDLE process_;
        ProcessIdentity identity_{};
        uintptr_t peb_ = 0;
        DWORD error_ = 0;
        std::vector<Module> modules_;
    };
} // namespace mapper_pe
