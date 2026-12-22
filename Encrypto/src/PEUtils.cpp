#include "CryptoPrimitives.h"
#include "PEUtils.h"
#include <windows.h>
#include <string.h>

#pragma comment(lib, "bcrypt.lib")

namespace Encrypto::PEUtils
{
    uint32_t ObfuscatePEHeader(uint8_t *peData, size_t peSize, uint8_t *outKey)
    {
        SetLastError(ERROR_SUCCESS);
        if (!peData || !outKey || peSize < sizeof(IMAGE_DOS_HEADER))
            return 0;

        const auto *dos = reinterpret_cast<IMAGE_DOS_HEADER *>(peData);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE)
            return 0;

        if (dos->e_lfanew < 0 || size_t(dos->e_lfanew) > peSize || sizeof(IMAGE_NT_HEADERS) > peSize -
            size_t(dos->e_lfanew))
            return 0;
        const auto *nt = reinterpret_cast<IMAGE_NT_HEADERS *>(peData + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE)
            return 0;

        const uint32_t hdrSize = nt->OptionalHeader.SizeOfHeaders;
        if (hdrSize == 0 || hdrSize > peSize)
            return 0;

        if (!CheckedRandom(outKey, PE_XOR_KEY_SIZE))
        {
            SetLastError(ERROR_GEN_FAILURE);
            return 0;
        }

        for (uint32_t i = 0; i < hdrSize; ++i)
        {
            peData[i] ^= outKey[i % PE_XOR_KEY_SIZE];
        }

        return hdrSize;
    }

    bool DeobfuscatePEHeader(uint8_t *peData, size_t peSize, const uint8_t *xorKey,
                             uint32_t hdrSize)
    {
        if (!peData || !xorKey || hdrSize == 0 || hdrSize > peSize)
        {
            return false;
        }

        for (uint32_t i = 0; i < hdrSize; ++i)
        {
            peData[i] ^= xorKey[i % PE_XOR_KEY_SIZE];
        }

        return true;
    }

    PeScrambleResult ScrambleOwnPEHeader(uint8_t *const base, size_t mappedSize)
    {
        PeScrambleResult result;
        const auto inside = [](size_t offset, size_t length, size_t size)
        {
            return offset <= size && length <= size - offset;
        };
        const auto invalid = [&]()
        {
            result.error = ERROR_BAD_EXE_FORMAT;
            return result;
        };
        if (!base || mappedSize > UINTPTR_MAX - reinterpret_cast<uintptr_t>(base) ||
            !inside(0, sizeof(IMAGE_DOS_HEADER), mappedSize))
            return invalid();
        IMAGE_DOS_HEADER dos;
        memcpy(&dos, base, sizeof(dos));
        if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0)
            return invalid();
        const size_t ntOffset = static_cast<size_t>(dos.e_lfanew);
        if (!inside(ntOffset, sizeof(IMAGE_NT_HEADERS), mappedSize))
            return invalid();
        IMAGE_NT_HEADERS nt;
        memcpy(&nt, base + ntOffset, sizeof(nt));
        if (nt.Signature != IMAGE_NT_SIGNATURE ||
            nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR_MAGIC ||
            nt.FileHeader.SizeOfOptionalHeader < sizeof(IMAGE_OPTIONAL_HEADER))
            return invalid();
        const size_t imageSize = nt.OptionalHeader.SizeOfImage;
        if (!imageSize || imageSize > mappedSize ||
            !inside(ntOffset, sizeof(nt), imageSize))
            return invalid();
        const size_t optionalOffset = ntOffset + offsetof(IMAGE_NT_HEADERS, OptionalHeader);
        if (!inside(optionalOffset, nt.FileHeader.SizeOfOptionalHeader, imageSize))
            return invalid();
        const size_t sectionOffset = optionalOffset + nt.FileHeader.SizeOfOptionalHeader;
        if (!nt.FileHeader.NumberOfSections || nt.FileHeader.NumberOfSections >
            (imageSize - sectionOffset) / sizeof(IMAGE_SECTION_HEADER))
            return invalid();
        const size_t headerEnd = sectionOffset +
                                 size_t(nt.FileHeader.NumberOfSections) * sizeof(IMAGE_SECTION_HEADER);
        if (headerEnd <= 2 || headerEnd > nt.OptionalHeader.SizeOfHeaders ||
            nt.OptionalHeader.SizeOfHeaders > imageSize)
            return invalid();

        // Snapshot every value needed after the first destructive operation.
        const auto directory = [&](size_t index)
        {
            return index < nt.OptionalHeader.NumberOfRvaAndSizes
                       ? nt.OptionalHeader.DataDirectory[index]
                       : IMAGE_DATA_DIRECTORY{};
        };
        const IMAGE_DATA_DIRECTORY exports = directory(IMAGE_DIRECTORY_ENTRY_EXPORT);
        const IMAGE_DATA_DIRECTORY relocations = directory(IMAGE_DIRECTORY_ENTRY_BASERELOC);
        const auto overlaps = [](const IMAGE_DATA_DIRECTORY &a,
                                 const IMAGE_DATA_DIRECTORY &b)
        {
            if (!a.Size || !b.Size) return false;
            return a.VirtualAddress <= b.VirtualAddress
                       ? size_t(b.VirtualAddress) - a.VirtualAddress < a.Size
                       : size_t(a.VirtualAddress) - b.VirtualAddress < b.Size;
        };
        const auto validDirectory = [&](const IMAGE_DATA_DIRECTORY &d)
        {
            if (!d.Size) return true;
            if (d.VirtualAddress < headerEnd || !inside(d.VirtualAddress, d.Size, imageSize))
                return false;
            // Preserve imports, unwind, TLS, resources and load configuration.
            for (size_t i = 0; i < IMAGE_NUMBEROF_DIRECTORY_ENTRIES; ++i)
            {
                if (i == IMAGE_DIRECTORY_ENTRY_EXPORT || i == IMAGE_DIRECTORY_ENTRY_BASERELOC ||
                    i == IMAGE_DIRECTORY_ENTRY_SECURITY)
                    continue; // SECURITY is a file offset.
                if (overlaps(d, directory(i))) return false;
            }
            return true;
        };
        if (!validDirectory(exports) || !validDirectory(relocations) ||
            overlaps(exports, relocations))
            return invalid();
        result.validated = true;
        const auto erase = [&](size_t offset, size_t length, bool flush)
        {
            EraseResult erased;
            if (!length) return erased;
            erased.present = true;
            DWORD old = 0;
            if (!VirtualProtect(base + offset, length, PAGE_READWRITE, &old))
            {
                erased.error = GetLastError();
                return erased;
            }
            SecureZeroMemory(base + offset, length);
            erased.erased = true;
            DWORD ignored = 0;
            if (!VirtualProtect(base + offset, length, old, &ignored))
            {
                erased.protectionRestored = false;
                erased.error = GetLastError();
            }
            if (flush && !FlushInstructionCache(GetCurrentProcess(), base + offset, length) &&
                !erased.error)
                erased.error = GetLastError();
            return erased;
        };
        result.headers = erase(2, headerEnd - 2, true);
        result.exports = erase(exports.VirtualAddress, exports.Size, false);
        result.relocations = erase(relocations.VirtualAddress, relocations.Size, false);
        const EraseResult *parts[3] = {&result.headers, &result.exports, &result.relocations};
        for (size_t i = 0; i < 3; ++i)
            if (!result.error && parts[i]->error) result.error = parts[i]->error;
        return result;
    }
} // namespace Encrypto::PEUtils
