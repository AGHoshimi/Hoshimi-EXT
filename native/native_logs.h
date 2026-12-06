#pragma once

#include <stdint.h>
#include <string>

namespace hoshimi {

// Install the documented Windows debug-output boundaries outside loader lock.
uint32_t InstallNativeLogHooks();

// Expose capabilities only after both hooks were successfully enabled.
bool NativeLogHooksInstalled();

// Describe the source encoding without claiming any private game logger coverage.
std::string NativeLogAdapterJson();

// Return the ANSI code page captured before the worker and producers start.
uint32_t NativeLogCodePage();

// Emit one explicitly marked A/W probe through the installed public API hooks.
void ProbeNativeLogHooks();

} // namespace hoshimi
