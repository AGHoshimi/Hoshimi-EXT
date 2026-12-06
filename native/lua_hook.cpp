#include "lua_hook.h"
#include "capture.h"

#include <Windows.h>
#include <MinHook.h>
#include <bcrypt.h>
#include <intrin.h>
#include <array>
#include <cstring>
#include <vector>

namespace {

constexpr char kModuleHash[] = "73e66dae0933855d9fa17649b464c20243406dff9dc914b784ab8fee8c7d587b";
constexpr uintptr_t kPCallRva = 0x2c480;
constexpr unsigned char kPCallBytes[] = {0x56, 0x53, 0x48, 0x83, 0xec, 0x28, 0x48, 0x8b,
    0x71, 0x10, 0x41, 0x83, 0xf9, 0x00, 0x0f, 0xb6};
constexpr unsigned char kTypeBytes[] = {0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0xcb,
    0xe8, 0x63, 0xfa, 0xff, 0xff, 0x48, 0x8b, 0x08};
constexpr unsigned char kStringBytes[] = {0x57, 0x56, 0x53, 0x48, 0x83, 0xec, 0x20, 0x89,
    0xd7, 0x48, 0x89, 0xce, 0x4c, 0x89, 0xc3, 0xe8};

using PCall = int(__cdecl*)(void*, int, int, int);
using Type = int(__cdecl*)(void*, int);
using ToString = const char* (__cdecl*)(void*, int, size_t*);

PCall original_pcall = nullptr;
Type lua_type = nullptr;
ToString lua_tolstring = nullptr;
HMODULE module = nullptr;
bool installed = false;

struct File {
    HANDLE handle = INVALID_HANDLE_VALUE;

    // Release the file even if hashing allocations fail during explicit initialization.
    ~File() {
        if (handle != INVALID_HANDLE_VALUE) { CloseHandle(handle); }
    }
};

struct ModuleReference {
    HMODULE handle = nullptr;

    // Keep a normal reference during validation, including exception and early-return paths.
    ~ModuleReference() {
        if (handle != nullptr) { FreeLibrary(handle); }
    }
};

// Hash the actual module's backing file; the independently checked entry bytes bind its live code.
DWORD VerifyFile(HMODULE loaded) {
    std::array<wchar_t, 32768> path{};
    const DWORD length = GetModuleFileNameW(loaded, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0) { return GetLastError(); }
    if (length >= path.size()) { return ERROR_INSUFFICIENT_BUFFER; }
    File file;
    file.handle = CreateFileW(path.data(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file.handle == INVALID_HANDLE_VALUE) { return GetLastError(); }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file.handle, &size)) { return GetLastError(); }
    if (size.QuadPart != 1030079) { return ERROR_REVISION_MISMATCH; }
    std::vector<unsigned char> data(static_cast<size_t>(size.QuadPart));
    DWORD read = 0;
    if (!ReadFile(file.handle, data.data(), static_cast<DWORD>(data.size()), &read, nullptr)) { return GetLastError(); }
    if (read != data.size()) { return ERROR_READ_FAULT; }
    std::array<unsigned char, 32> digest{};
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, data.data(), read, digest.data(), static_cast<ULONG>(digest.size())) < 0) {
        return ERROR_GEN_FAILURE;
    }
    constexpr char digits[] = "0123456789abcdef";
    for (size_t index = 0; index < digest.size(); ++index) {
        if (digits[digest[index] >> 4] != kModuleHash[2 * index] ||
            digits[digest[index] & 15] != kModuleHash[2 * index + 1]) {
            return ERROR_REVISION_MISMATCH;
        }
    }
    return ERROR_SUCCESS;
}

// Resolve only the profiled RVA and reject an entry already changed by another hook.
FARPROC VerifiedExport(HMODULE loaded, const char* name, uintptr_t rva, const unsigned char* bytes, size_t size) {
    const auto address = GetProcAddress(loaded, name);
    if (address == nullptr || reinterpret_cast<uintptr_t>(address) != reinterpret_cast<uintptr_t>(loaded) + rva) {
        return nullptr;
    }
    return std::memcmp(reinterpret_cast<const void*>(address), bytes, size) == 0 ? address : nullptr;
}

// Observe only the returned error object; string-only access avoids Lua coercion and stack mutation.
int __cdecl ObservePCall(void* state, int arguments, int results, int error_handler) {
    const int status = original_pcall(state, arguments, results, error_handler);
    const DWORD saved_error = GetLastError();
    if (status != 0 && hoshimi::CollectionEnabled()) {
        const int type = lua_type(state, -1);
        size_t length = 0;
        const char* message = type == 4 ? lua_tolstring(state, -1, &length) : nullptr;
        hoshimi::CaptureLuaError(message, length, status, type,
            reinterpret_cast<uintptr_t>(state), reinterpret_cast<uintptr_t>(_ReturnAddress()));
    }
    SetLastError(saved_error);
    return status;
}

// Pin the verified module and enable a single hook outside loader lock.
DWORD Install() {
    if (installed) { return ERROR_SUCCESS; }
    ModuleReference reference;
    if (!GetModuleHandleExW(0, L"tolua.dll", &reference.handle)) { return GetLastError(); }
    const HMODULE loaded = reference.handle;
    const DWORD identity = VerifyFile(loaded);
    if (identity != ERROR_SUCCESS) { return identity; }
    const auto pcall = VerifiedExport(loaded, "lua_pcall", kPCallRva, kPCallBytes, sizeof(kPCallBytes));
    const auto type = VerifiedExport(loaded, "lua_type", 0x2a420, kTypeBytes, sizeof(kTypeBytes));
    const auto string = VerifiedExport(loaded, "lua_tolstring", 0x2aca0, kStringBytes, sizeof(kStringBytes));
    if (pcall == nullptr || type == nullptr || string == nullptr) { return ERROR_REVISION_MISMATCH; }
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
        reinterpret_cast<LPCWSTR>(pcall), &module)) { return GetLastError(); }
    const auto initialized = MH_Initialize();
    if (initialized != MH_OK && initialized != MH_ERROR_ALREADY_INITIALIZED) { return ERROR_GEN_FAILURE; }
    lua_type = reinterpret_cast<Type>(type);
    lua_tolstring = reinterpret_cast<ToString>(string);
    auto* target = reinterpret_cast<void*>(pcall);
    if (MH_CreateHook(target, reinterpret_cast<void*>(&ObservePCall), reinterpret_cast<void**>(&original_pcall)) != MH_OK) {
        return ERROR_NOT_SUPPORTED;
    }
    if (MH_EnableHook(target) != MH_OK) {
        MH_RemoveHook(target);
        return ERROR_GEN_FAILURE;
    }
    installed = true;
    return ERROR_SUCCESS;
}

} // namespace

namespace hoshimi {

// No C++ allocation exception may cross the exported initialization boundary.
uint32_t InstallLuaHook() {
    try { return Install(); }
    catch (...) { return ERROR_NOT_ENOUGH_MEMORY; }
}

// Lifecycle calls install before the worker starts; hook state is immutable afterwards.
bool LuaHookInstalled() {
    return installed;
}

// Describe a native Lua boundary without claiming IL2CPP method or game callback coverage.
std::string LuaAdapterJson() {
    if (!installed) { return "null"; }
    return "{\"name\":\"aethergazer.tolua.lua_pcall\",\"module_sha256\":\"" + std::string(kModuleHash) +
        "\",\"module_base\":" + std::to_string(reinterpret_cast<uintptr_t>(module)) +
        ",\"lua_pcall_rva\":" + std::to_string(kPCallRva) + "}";
}

} // namespace hoshimi
