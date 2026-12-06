#pragma once

#include <stdint.h>
#include <string>

namespace hoshimi {

// Install once against the verified, already-loaded tolua build; retain the trampoline until exit.
uint32_t InstallLuaHook();

// Return the successfully installed adapter identity for the worker's handshake.
std::string LuaAdapterJson();

// Advertise the Lua capability only after the hook was installed successfully.
bool LuaHookInstalled();

} // namespace hoshimi
