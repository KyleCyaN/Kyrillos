#pragma once

// Compatibility spelling for an immutable string literal. No mutable lazy
// decryption buffer or initialization flag is shared between threads.
// String obfuscation is intentionally disabled; literals remain in the binary.
#define EncStr(s) (static_cast<const char *>(s))
