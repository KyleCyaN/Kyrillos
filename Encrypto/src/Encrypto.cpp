#include "Encrypto.h"
#include <windows.h>

namespace Encrypto
{
    void SecureZero(void *buf, size_t len)
    {
        if (buf && len > 0)
        {
            SecureZeroMemory(buf, len);
        }
    }
} // namespace Encrypto
