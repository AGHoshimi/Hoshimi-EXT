#pragma once

#include <stddef.h>
#include <stdint.h>

namespace hoshimi {

// Read admission before inspecting a Lua error on the thread that owns its state.
bool CollectionEnabled();

// Copy bounded error bytes without invoking Lua, allocating, or performing I/O.
void CaptureLuaError(const char* message, size_t length, int status, int error_type,
    uintptr_t state, uintptr_t caller);

enum class NativeLogSource { DebugAnsi, DebugWide };

// Copy an already bounded debug-output prefix; decoding and serialization run on the worker.
void CaptureNativeOutput(const char* message, uint32_t length, NativeLogSource source,
    bool truncated, uintptr_t caller, bool collector_probe);

} // namespace hoshimi
