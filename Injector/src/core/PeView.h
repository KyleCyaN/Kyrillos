#pragma once
#include <Windows.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

// Internal mapper address domains. No implicit conversion between them.
namespace mapper_pe
{
    struct FileOffset
    {
        size_t value;
    };

    struct Rva
    {
        uint32_t value;
    };

    struct RemoteVa
    {
        uintptr_t value;
    };

    struct ByteSpan
    {
        const uint8_t *data;
        size_t size;

        bool contains(FileOffset offset, size_t length) const noexcept
        {
            return offset.value <= size && length <= size - offset.value;
        }

        std::optional<ByteSpan> subspan(FileOffset offset,
                                        size_t length) const noexcept
        {
            if (!contains(offset, length) ||
                (!data && (length != 0 || offset.value != 0)))
                return std::nullopt;
            return ByteSpan{offset.value == 0 ? data : data + offset.value, length};
        }

        template<class T>
        bool read(FileOffset offset, T &out) const noexcept
        {
            static_assert(std::is_trivially_copyable_v<T>);
            auto bytes = subspan(offset, sizeof(T));
            if (!bytes)
                return false;
            std::memcpy(&out, bytes->data, sizeof(T));
            return true;
        }
    };

    class RemoteImage
    {
    public:
        static std::optional<RemoteImage> create(RemoteVa base,
                                                 size_t size) noexcept
        {
            if (size > UINTPTR_MAX - base.value)
                return std::nullopt;
            return RemoteImage(base, size);
        }

        std::optional<RemoteVa> address(Rva rva, size_t length) const noexcept
        {
            if (rva.value > size_ || length > size_ - rva.value)
                return std::nullopt;
            return RemoteVa{base_.value + rva.value}; // create proved the entire image.
        }

        RemoteVa base() const noexcept
        {
            return base_;
        }

    private:
        RemoteImage(RemoteVa base, size_t size) : base_(base), size_(size)
        {
        }

        RemoteVa base_;
        size_t size_;
    };

    struct TlsInfo
    {
        bool present = false;
        IMAGE_TLS_DIRECTORY64 directory{};
        Rva index{};
        std::optional<Rva> start, end, callbacks;
        size_t templateSize = 0;
    };

    struct RelocationCounts
    {
        size_t blocks = 0, entries = 0, patched = 0;
    };

    struct ImportSymbol
    {
        Rva destination;
        bool byOrdinal;
        WORD ordinal;
        std::string name;
    };

    struct ImportModule
    {
        std::string name;
        std::vector<ImportSymbol> symbols;
    };

    // Borrows immutable file bytes; the input vector must outlive this view and
    // all synchronous visitors. Metadata is copied, never cast from unaligned
    // input.
    class PeView
    {
    public:
        static std::optional<PeView> parse(ByteSpan file)
        {
            PeView view(file);
            IMAGE_DOS_HEADER dos{};
            if (!file.read(FileOffset{0}, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE ||
                dos.e_lfanew < 0)
                return std::nullopt;
            const size_t ntOffset = static_cast<size_t>(dos.e_lfanew);
            constexpr size_t prefix = offsetof(IMAGE_NT_HEADERS64, OptionalHeader);
            if (!file.contains(FileOffset{ntOffset}, prefix) ||
                !file.read(FileOffset{ntOffset}, view.nt_.Signature) ||
                !file.read(FileOffset{ntOffset + sizeof(DWORD)}, view.nt_.FileHeader) ||
                view.nt_.Signature != IMAGE_NT_SIGNATURE ||
                view.nt_.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64)
                return std::nullopt;
            const size_t optionalOffset = ntOffset + prefix;
            const size_t optionalSize = view.nt_.FileHeader.SizeOfOptionalHeader;
            constexpr size_t directoryOffset =
                    offsetof(IMAGE_OPTIONAL_HEADER64, DataDirectory);
            auto optional = file.subspan(FileOffset{optionalOffset}, optionalSize);
            if (!optional || optionalSize < directoryOffset)
                return std::nullopt;
            std::memcpy(&view.nt_.OptionalHeader, optional->data,
                        (std::min)(optionalSize, sizeof(IMAGE_OPTIONAL_HEADER64)));
            const auto &oh = view.nt_.OptionalHeader;
            if (oh.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
                oh.NumberOfRvaAndSizes >
                (optionalSize - directoryOffset) / sizeof(IMAGE_DATA_DIRECTORY) ||
                oh.SizeOfImage == 0 || oh.SizeOfHeaders > oh.SizeOfImage ||
                !file.contains(FileOffset{0}, oh.SizeOfHeaders) ||
                oh.SizeOfImage > UINT64_MAX - oh.ImageBase ||
                !view.imageContains(Rva{oh.AddressOfEntryPoint}, 1))
                return std::nullopt;
            const size_t sectionOffset =
                    optionalOffset + optionalSize; // subspan proved this sum.
            const size_t count = view.nt_.FileHeader.NumberOfSections;
            if (sectionOffset > file.size ||
                count > (file.size - sectionOffset) / sizeof(IMAGE_SECTION_HEADER) ||
                sectionOffset > oh.SizeOfHeaders ||
                count >
                (oh.SizeOfHeaders - sectionOffset) / sizeof(IMAGE_SECTION_HEADER))
                return std::nullopt;
            view.sections_.reserve(count);
            for (size_t i = 0; i < count; ++i)
            {
                IMAGE_SECTION_HEADER section{};
                if (!file.read(FileOffset{sectionOffset + i * sizeof(section)},
                               section) ||
                    !view.imageContains(
                        Rva{section.VirtualAddress},
                        (std::max)(section.Misc.VirtualSize, section.SizeOfRawData)) ||
                    (section.SizeOfRawData != 0 &&
                     !file.contains(FileOffset{section.PointerToRawData},
                                    section.SizeOfRawData)))
                    return std::nullopt;
                view.sections_.push_back(section);
            }
            for (size_t i = 0; i < (std::min)(size_t{IMAGE_NUMBEROF_DIRECTORY_ENTRIES},
                                              size_t{oh.NumberOfRvaAndSizes});
                 ++i)
            {
                auto dir = view.directory(i);
                if (dir.Size == 0)
                    continue;
                // SECURITY uses a file offset, not an RVA; it is not mapped.
                if (i == IMAGE_DIRECTORY_ENTRY_SECURITY)
                {
                    if (!file.contains(FileOffset{dir.VirtualAddress}, dir.Size))
                        return std::nullopt;
                } else if (!view.imageContains(Rva{dir.VirtualAddress}, dir.Size))
                {
                    return std::nullopt;
                }
            }
            // Own validated import strings/thunks before any remote allocation.
            // Mapping visits this immutable plan without allocating or parsing again.
            if (!view.walkImports(
                [&](size_t, const std::string &name)
                {
                    view.imports_.push_back(ImportModule{name, {}});
                    return true;
                },
                [&](size_t, size_t, Rva destination, bool byOrdinal, WORD ordinal,
                    const std::string &name)
                {
                    view.imports_.back().symbols.push_back(
                        ImportSymbol{destination, byOrdinal, ordinal, name});
                    return true;
                }))
                return std::nullopt;
            RelocationCounts counts;
            if (!view.visitRelocations([](Rva)
                {
                    return true;
                }, counts) ||
                !view.tlsInfo(view.tls_))
                return std::nullopt;
            return view;
        }

        const IMAGE_NT_HEADERS64 &headers() const noexcept
        {
            return nt_;
        }

        const std::vector<IMAGE_SECTION_HEADER> &sections() const noexcept
        {
            return sections_;
        }

        const TlsInfo &tls() const noexcept
        {
            return tls_;
        }

        std::optional<ByteSpan> fileSpan(FileOffset offset,
                                         size_t length) const noexcept
        {
            return file_.subspan(offset, length);
        }

        bool imageContains(Rva rva, size_t length) const noexcept
        {
            const size_t size = nt_.OptionalHeader.SizeOfImage;
            return rva.value <= size && length <= size - rva.value;
        }

        IMAGE_DATA_DIRECTORY directory(size_t index) const noexcept
        {
            if (index >= IMAGE_NUMBEROF_DIRECTORY_ENTRIES ||
                index >= nt_.OptionalHeader.NumberOfRvaAndSizes)
                return {};
            return nt_.OptionalHeader.DataDirectory[index];
        }

        std::optional<FileOffset> rvaToFileOffset(Rva rva,
                                                  size_t length) const noexcept
        {
            if (!imageContains(rva, length))
                return std::nullopt;
            const size_t headers = nt_.OptionalHeader.SizeOfHeaders;
            if (rva.value < headers && length <= headers - rva.value)
                return FileOffset{rva.value}; // Offset zero is a valid result.
            for (const auto &section: sections_)
            {
                if (rva.value < section.VirtualAddress)
                    continue;
                const size_t displacement = rva.value - section.VirtualAddress;
                const size_t extent =
                        (std::max)(section.Misc.VirtualSize, section.SizeOfRawData);
                if (displacement >= extent)
                    continue;
                if (displacement > section.SizeOfRawData ||
                    length > section.SizeOfRawData - displacement)
                    return std::nullopt; // Virtual zero-fill has no file backing.
                const FileOffset offset{size_t{section.PointerToRawData} + displacement};
                if (!file_.contains(offset, length))
                    return std::nullopt;
                return offset;
            }
            return std::nullopt;
        }

        std::optional<Rva> preferredVaToRva(uint64_t va,
                                            size_t length) const noexcept
        {
            if (va < nt_.OptionalHeader.ImageBase)
                return std::nullopt;
            const uint64_t displacement = va - nt_.OptionalHeader.ImageBase;
            if (displacement > UINT32_MAX ||
                !imageContains(Rva{static_cast<uint32_t>(displacement)}, length))
                return std::nullopt;
            return Rva{static_cast<uint32_t>(displacement)};
        }

        // Reproduce the existing VirtualAlloc + header/section copies without
        // allocating SizeOfImage locally. Unwritten bytes remain zero, including BSS.
        bool readImage(Rva rva, void *out, size_t length) const noexcept
        {
            if (!imageContains(rva, length))
                return false;
            if (length == 0)
                return true;
            std::memset(out, 0, length);
            const size_t begin = rva.value,
                    end = begin + length; // bounded by SizeOfImage.
            auto overlay = [&](FileOffset source, Rva destination, size_t count)
            {
                const size_t first = (std::max)(begin, size_t{destination.value});
                const size_t last = (std::min)(end, size_t{destination.value} + count);
                if (first >= last)
                    return true;
                auto bytes = file_.subspan(
                    FileOffset{source.value + (first - destination.value)}, last - first);
                if (!bytes)
                    return false;
                std::memcpy(static_cast<uint8_t *>(out) + (first - begin), bytes->data,
                            bytes->size);
                return true;
            };
            if (!overlay(FileOffset{0}, Rva{0}, nt_.OptionalHeader.SizeOfHeaders))
                return false;
            for (const auto &section: sections_)
                if (section.SizeOfRawData &&
                    !overlay(FileOffset{section.PointerToRawData},
                             Rva{section.VirtualAddress}, section.SizeOfRawData))
                    return false;
            return true;
        }

        template<class T>
        bool readImage(Rva rva, T &out) const noexcept
        {
            static_assert(std::is_trivially_copyable_v<T>);
            return readImage(rva, &out, sizeof(T));
        }

        bool stringAt(Rva rva, std::string &out) const
        {
            out.clear();
            if (!imageContains(rva, 1))
                return false;
            size_t remaining = nt_.OptionalHeader.SizeOfImage - rva.value;
            while (remaining)
            {
                char bytes[256];
                const size_t count = (std::min)(remaining, sizeof(bytes));
                if (!readImage(rva, bytes, count))
                    return false;
                const auto *terminator =
                        static_cast<const char *>(std::memchr(bytes, 0, count));
                out.append(bytes, terminator ? size_t(terminator - bytes) : count);
                if (terminator)
                    return true;
                remaining -= count;
                if (remaining)
                    rva.value += static_cast<uint32_t>(count); // Inside the proven range.
            }
            return false;
        }

        template<class ModuleVisitor, class ImportVisitor>
        bool visitImports(ModuleVisitor onModule, ImportVisitor onImport) const
        {
            for (size_t i = 0; i < imports_.size(); ++i)
            {
                const auto &module = imports_[i];
                if (!onModule(i, module.name))
                    return false;
                for (size_t j = 0; j < module.symbols.size(); ++j)
                {
                    const auto &symbol = module.symbols[j];
                    if (!onImport(i, j, symbol.destination, symbol.byOrdinal,
                                  symbol.ordinal, symbol.name))
                        return false;
                }
            }
            return true;
        }

    private:
        template<class ModuleVisitor, class ImportVisitor>
        bool walkImports(ModuleVisitor onModule, ImportVisitor onImport) const
        {
            const auto dir = directory(IMAGE_DIRECTORY_ENTRY_IMPORT);
            if (dir.Size == 0)
                return true;
            size_t consumed = 0, module = 0;
            while (consumed <= dir.Size &&
                   sizeof(IMAGE_IMPORT_DESCRIPTOR) <= dir.Size - consumed)
            {
                IMAGE_IMPORT_DESCRIPTOR descriptor{};
                if (!readImage(Rva{dir.VirtualAddress + static_cast<DWORD>(consumed)},
                               descriptor))
                    return false;
                if (descriptor.Name == 0)
                    return true; // Preserve the existing terminator convention.
                std::string name;
                if (!stringAt(Rva{descriptor.Name}, name) || descriptor.FirstThunk == 0 ||
                    !onModule(module, name))
                    return false;
                Rva source{
                    descriptor.OriginalFirstThunk
                        ? descriptor.OriginalFirstThunk
                        : descriptor.FirstThunk
                };
                Rva destination{descriptor.FirstThunk};
                size_t symbol = 0;
                for (;;)
                {
                    IMAGE_THUNK_DATA64 thunk{};
                    if (!readImage(source, thunk))
                        return false;
                    if (thunk.u1.AddressOfData == 0)
                        break;
                    const bool ordinal = (thunk.u1.Ordinal & IMAGE_ORDINAL_FLAG64) != 0;
                    WORD hint = 0;
                    name.clear();
                    if (!ordinal)
                    {
                        if (thunk.u1.AddressOfData > UINT32_MAX)
                            return false;
                        Rva importName{static_cast<DWORD>(thunk.u1.AddressOfData)};
                        if (!readImage(importName, hint) ||
                            !advance(importName, sizeof(hint)) || !stringAt(importName, name))
                            return false;
                    }
                    if (!imageContains(destination, sizeof(uint64_t)) ||
                        !onImport(module, symbol, destination, ordinal,
                                  static_cast<WORD>(thunk.u1.Ordinal & 0xFFFF), name) ||
                        !advance(source, sizeof(thunk)) ||
                        !advance(destination, sizeof(uint64_t)))
                        return false;
                    ++symbol;
                }
                ++module;
                consumed += sizeof(descriptor); // Proved within dir.Size before reading.
            }
            return false; // Missing descriptor terminator within the directory.
        }

    public:
        template<class Visitor>
        bool visitRelocations(Visitor onFixup, RelocationCounts &counts) const
        {
            counts = {};
            const auto dir = directory(IMAGE_DIRECTORY_ENTRY_BASERELOC);
            size_t consumed = 0;
            while (consumed < dir.Size)
            {
                const size_t remaining = dir.Size - consumed;
                Rva blockRva{dir.VirtualAddress + static_cast<DWORD>(consumed)};
                IMAGE_BASE_RELOCATION block{};
                if (remaining < sizeof(block))
                    return allZero(blockRva, remaining);
                if (!readImage(blockRva, block))
                    return false;
                if (block.SizeOfBlock == 0)
                    return block.VirtualAddress == 0 && allZero(blockRva, remaining);
                if (block.SizeOfBlock < sizeof(block) || block.SizeOfBlock > remaining ||
                    (block.SizeOfBlock - sizeof(block)) % sizeof(WORD) != 0)
                    return false;
                const size_t count = (block.SizeOfBlock - sizeof(block)) / sizeof(WORD);
                Rva entryRva = blockRva;
                if (!advance(entryRva, sizeof(block)))
                    return false;
                for (size_t i = 0; i < count; ++i)
                {
                    WORD entry;
                    if (!readImage(entryRva, entry))
                        return false;
                    if ((entry >> 12) == IMAGE_REL_BASED_DIR64)
                    {
                        const DWORD displacement = entry & 0xFFF;
                        if (displacement > UINT32_MAX - block.VirtualAddress)
                            return false;
                        Rva target{block.VirtualAddress + displacement};
                        if (!imageContains(target, sizeof(uint64_t)) || !onFixup(target))
                            return false;
                        ++counts.patched;
                    }
                    // Preserve the existing handling of ABSOLUTE and unsupported types.
                    if (!advance(entryRva, sizeof(entry)))
                        return false;
                }
                ++counts.blocks;
                counts.entries += count;
                consumed += block.SizeOfBlock;
            }
            return true;
        }

    private:
        explicit PeView(ByteSpan file) : file_(file)
        {
        }

        static bool advance(Rva &rva, size_t length) noexcept
        {
            if (length > UINT32_MAX - rva.value)
                return false;
            rva.value += static_cast<uint32_t>(length);
            return true;
        }

        bool allZero(Rva rva, size_t length) const noexcept
        {
            if (!imageContains(rva, length))
                return false;
            while (length)
            {
                uint8_t bytes[256];
                const size_t count = (std::min)(length, sizeof(bytes));
                if (!readImage(rva, bytes, count))
                    return false;
                for (size_t i = 0; i < count; ++i)
                    if (bytes[i] != 0)
                        return false;
                length -= count;
                if (length)
                    rva.value += static_cast<uint32_t>(count); // Inside the proven range.
            }
            return true;
        }

        bool tlsInfo(TlsInfo &out) const noexcept
        {
            out = {};
            const auto dir = directory(IMAGE_DIRECTORY_ENTRY_TLS);
            if (dir.Size == 0)
                return true;
            if (dir.Size < sizeof(out.directory) ||
                !readImage(Rva{dir.VirtualAddress}, out.directory))
                return false;
            const auto &tls = out.directory;
            auto index = preferredVaToRva(tls.AddressOfIndex, sizeof(DWORD));
            if (!index)
                return false;
            out.index = *index;
            if (tls.EndAddressOfRawData < tls.StartAddressOfRawData)
                return false;
            const uint64_t length = tls.EndAddressOfRawData - tls.StartAddressOfRawData;
            if (length > SIZE_MAX - tls.SizeOfZeroFill)
                return false;
            out.templateSize = static_cast<size_t>(length);
            if (tls.StartAddressOfRawData || tls.EndAddressOfRawData)
            {
                out.start = preferredVaToRva(tls.StartAddressOfRawData, out.templateSize);
                out.end = preferredVaToRva(tls.EndAddressOfRawData, 0);
                if (!out.start || !out.end)
                    return false;
            }
            if (tls.AddressOfCallBacks)
            {
                out.callbacks =
                        preferredVaToRva(tls.AddressOfCallBacks, sizeof(uint64_t));
                if (!out.callbacks)
                    return false;
                Rva cursor = *out.callbacks;
                for (;;)
                {
                    uint64_t callback;
                    if (!readImage(cursor, callback))
                        return false;
                    if (!callback)
                        break;
                    if (!preferredVaToRva(callback, 1) ||
                        !advance(cursor, sizeof(callback)))
                        return false;
                }
            }
            out.present = true;
            return true;
        }

        ByteSpan file_;
        IMAGE_NT_HEADERS64 nt_{};
        std::vector<IMAGE_SECTION_HEADER> sections_;
        std::vector<ImportModule> imports_;
        TlsInfo tls_;
    };
} // namespace mapper_pe
