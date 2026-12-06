#pragma once

#include <stdint.h>
#include <wchar.h>

#ifdef HOSHIMI_EXT_BUILD
#define HOSHIMI_EXT_API __declspec(dllexport)
#else
#define HOSHIMI_EXT_API __declspec(dllimport)
#endif

#ifdef __cplusplus
extern "C" {
#endif

// Return the C ABI version before the caller passes any arguments to the DLL.
HOSHIMI_EXT_API uint32_t __cdecl HoshimiExtGetAbiVersion(void);

// Connect once to an existing local collector, outside the Windows loader lock.
HOSHIMI_EXT_API uint32_t __cdecl HoshimiExtInitialize(const wchar_t* pipe_name);

// Remote-thread-compatible entry: hook the verified Lua module and Windows debug output.
HOSHIMI_EXT_API uint32_t __stdcall HoshimiExtAttach(void* pipe_name);

// Copy a UTF-8 diagnostic message into the bounded queue while collection is enabled.
HOSHIMI_EXT_API uint32_t __cdecl HoshimiExtCaptureText(const char* text, uint32_t length);

// Stop the worker with a bounded wait; the DLL remains loaded until process exit.
HOSHIMI_EXT_API uint32_t __cdecl HoshimiExtShutdown(void);

// Remote thread wrapper for Shutdown; the unused argument must be null.
HOSHIMI_EXT_API uint32_t __stdcall HoshimiExtShutdownThread(void* unused);

#ifdef __cplusplus
}
#endif
