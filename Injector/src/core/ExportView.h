#pragma once
#include "PeView.h"
#include <functional>

namespace mapper_pe
{
    struct ExportTarget
    {
        Rva rva{};
        std::string forwarder;
    };

    // Reader addresses an image layout (not file offsets). Both PeView and remote
    // image readers implement this same bounded contract.
    class ExportView
    {
    public:
        using Reader = std::function<bool(Rva, void *, size_t)>;

        ExportView(size_t imageSize, IMAGE_DATA_DIRECTORY directory, Reader reader)
            : size_(imageSize), directory_(directory), reader_(std::move(reader))
        {
        }

        bool validate() const
        {
            if (directory_.Size == 0) return true;
            IMAGE_EXPORT_DIRECTORY exp{};
            if (directory_.Size < sizeof(exp) || !contains(directory_.VirtualAddress, directory_.Size) ||
                !read(directory_.VirtualAddress, exp) ||
                !array(exp.AddressOfFunctions, exp.NumberOfFunctions, sizeof(DWORD)) ||
                !array(exp.AddressOfNames, exp.NumberOfNames, sizeof(DWORD)) ||
                !array(exp.AddressOfNameOrdinals, exp.NumberOfNames, sizeof(WORD)))
                return false;
            for (uint32_t i = 0; i < exp.NumberOfFunctions; ++i)
            {
                DWORD function = 0;
                if (!read(exp.AddressOfFunctions + size_t{i} * sizeof(DWORD), function)) return false;
                if (!function) continue; // Sparse export tables are legal.
                if (!contains(function, 1)) return false;
                if (function >= directory_.VirtualAddress && function - directory_.VirtualAddress < directory_.Size)
                {
                    std::string forwarder;
                    if (!string(function, size_t{directory_.VirtualAddress} + directory_.Size, forwarder) ||
                        forwarder.empty())
                        return false;
                }
            }
            for (uint32_t i = 0; i < exp.NumberOfNames; ++i)
            {
                DWORD name = 0;
                WORD ordinal = 0;
                std::string text;
                if (!read(exp.AddressOfNames + size_t{i} * sizeof(DWORD), name) ||
                    !read(exp.AddressOfNameOrdinals + size_t{i} * sizeof(WORD), ordinal) ||
                    ordinal >= exp.NumberOfFunctions || !string(name, size_, text))
                    return false;
            }
            return true;
        }

        std::optional<ExportTarget> find(const std::string &name,
                                         std::optional<WORD> ordinal = {}) const
        {
            IMAGE_EXPORT_DIRECTORY exp{};
            if (directory_.Size < sizeof(exp) ||
                !contains(directory_.VirtualAddress, directory_.Size) ||
                !read(directory_.VirtualAddress, exp) ||
                !array(exp.AddressOfFunctions, exp.NumberOfFunctions, sizeof(DWORD)) ||
                !array(exp.AddressOfNames, exp.NumberOfNames, sizeof(DWORD)) ||
                !array(exp.AddressOfNameOrdinals, exp.NumberOfNames, sizeof(WORD)))
                return std::nullopt;
            uint32_t index = UINT32_MAX;
            if (ordinal)
            {
                if (*ordinal < exp.Base)
                    return std::nullopt;
                index = *ordinal - exp.Base;
            } else
            {
                for (uint32_t i = 0; i < exp.NumberOfNames; ++i)
                {
                    DWORD nameRva = 0;
                    WORD slot = 0;
                    std::string candidate;
                    if (!read(exp.AddressOfNames + i * sizeof(DWORD), nameRva) ||
                        !string(nameRva, size_, candidate))
                        return std::nullopt;
                    if (candidate != name)
                        continue;
                    if (!read(exp.AddressOfNameOrdinals + i * sizeof(WORD), slot))
                        return std::nullopt;
                    index = slot;
                    break;
                }
            }
            DWORD function = 0;
            if (index >= exp.NumberOfFunctions ||
                !read(exp.AddressOfFunctions + index * sizeof(DWORD), function) ||
                function == 0 || !contains(function, 1))
                return std::nullopt;
            ExportTarget target{Rva{function}, {}};
            if (function >= directory_.VirtualAddress &&
                function - directory_.VirtualAddress < directory_.Size &&
                !string(function, size_t{directory_.VirtualAddress} + directory_.Size,
                        target.forwarder))
                return std::nullopt;
            return target;
        }

    private:
        bool contains(size_t offset, size_t bytes) const
        {
            return offset <= size_ && bytes <= size_ - offset;
        }

        bool array(uint32_t offset, uint32_t count, size_t width) const
        {
            return offset <= size_ && count <= (size_ - offset) / width;
        }

        template<class T>
        bool read(size_t offset, T &value) const
        {
            return contains(offset, sizeof(T)) && offset <= UINT32_MAX &&
                   reader_(Rva{static_cast<uint32_t>(offset)}, &value, sizeof(T));
        }

        bool string(size_t offset, size_t end, std::string &out) const
        {
            if (end > size_ || offset >= end)
                return false;
            while (offset < end)
            {
                char bytes[128];
                // Do not read beyond a terminator into the next protected page. Windows
                // pages are multiples of this aligned 16-byte granule.
                const size_t count = (std::min)(size_t{16} - (offset % 16), end - offset);
                if (offset > UINT32_MAX ||
                    !reader_(Rva{static_cast<uint32_t>(offset)}, bytes, count))
                    return false;
                for (size_t i = 0; i < count; ++i)
                {
                    if (bytes[i] == 0)
                        return true;
                    out.push_back(bytes[i]);
                }
                offset += count;
            }
            return false;
        }

        size_t size_;
        IMAGE_DATA_DIRECTORY directory_;
        Reader reader_;
    };
} // namespace mapper_pe
