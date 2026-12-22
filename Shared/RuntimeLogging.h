#pragma once
#include <Windows.h>

// Runtime diagnostics follow the build mode; Release never emits DebugView.
// This macro also avoids evaluating diagnostic-only arguments in Release.
#ifndef NDEBUG
#define KYRILLOS_DEBUG_OUTPUT(message) ::OutputDebugStringA(message)
#else
#define KYRILLOS_DEBUG_OUTPUT(message) ((void)0)
#endif
