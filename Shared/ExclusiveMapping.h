#pragma once

#include <windows.h>

namespace SharedMapping
{
    // Never initialize or trust an object created by another process/session.
    // The caller owns the returned handle and must supply an explicit descriptor.
    inline HANDLE CreateExclusive(SECURITY_ATTRIBUTES *attributes, DWORD bytes,
                                  const wchar_t *name) noexcept
    {
        if (!attributes || !attributes->lpSecurityDescriptor)
        {
            SetLastError(ERROR_INVALID_SECURITY_DESCR);
            return nullptr;
        }
        if (!bytes || !name || !*name)
        {
            SetLastError(ERROR_INVALID_PARAMETER);
            return nullptr;
        }
        SetLastError(ERROR_SUCCESS);
        HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, attributes,
                                            PAGE_READWRITE, 0, bytes, name);
        const DWORD error = GetLastError();
        if (mapping && error == ERROR_ALREADY_EXISTS)
        {
            CloseHandle(mapping);
            mapping = nullptr;
        }
        SetLastError(error);
        return mapping;
    }
} // namespace SharedMapping
