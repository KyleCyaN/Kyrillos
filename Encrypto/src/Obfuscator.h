#pragma once
#include <windows.h>

// ── Control-flow obfuscation macros ────────────────────────────────────
// Insert OBF_BRANCH into a function body to create an opaque true/false
// split that neither the optimizer nor the disassembler can resolve.
// The "else" path contains dead junk that is never executed but adds
// confusing CFG edges for static analysis tools.
// ────────────────────────────────────────────────────────────────────────

namespace Encrypto
{
    __declspec(noinline) inline bool OpaqueTrue()
    {
        volatile int x = 1;
        return x != 0;
    }

    __declspec(noinline) inline bool OpaqueFalse()
    {
        volatile int x = 0;
        return x != 0;
    }

    __declspec(noinline) inline DWORD OpaqueVal()
    {
        volatile DWORD v = GetTickCount();
        return v ^ 0xDEADBEEF;
    }
} // namespace Encrypto

#define OBF_BRANCH                                                             \
  if (Encrypto::OpaqueTrue()) {                                                \
  } else {                                                                     \
    volatile DWORD _j = Encrypto::OpaqueVal();                                 \
    (void)_j;                                                                  \
  }
