#include "native_logs.h"
#include "capture.h"
#include "hoshimi_ext_wire.h"

#include <Windows.h>
#include <MinHook.h>
#include <intrin.h>
#include <cstring>
#include <cwchar>

namespace {

using DebugAnsi = void(WINAPI*)(LPCSTR);
using DebugWide = void(WINAPI*)(LPCWSTR);

DebugAnsi original_ansi = nullptr;
DebugWide original_wide = nullptr;
bool installed = false;
UINT code_page = 0;
thread_local uint32_t output_depth = 0;
thread_local bool collector_probe = false;

// Suppress the nested A/W forwarding performed by Windows, keeping the caller's original encoding.
void WINAPI ObserveAnsi(LPCSTR message) {
    const DWORD saved_error = GetLastError();
    if (output_depth++ == 0 && message != nullptr && hoshimi::CollectionEnabled()) {
        constexpr size_t limit = hoshimi::wire::kNativeLogLimit;
        const size_t length = strnlen_s(message, limit + 1);
        if (length != 0) {
            hoshimi::CaptureNativeOutput(message, static_cast<uint32_t>(length > limit ? limit : length),
                hoshimi::NativeLogSource::DebugAnsi, length > limit, reinterpret_cast<uintptr_t>(_ReturnAddress()), collector_probe);
        }
    }
    SetLastError(saved_error);
    original_ansi(message);
    --output_depth;
}

// Copy UTF-16 before Windows converts it for a debugger; do not install a debugger or swallow exceptions.
void WINAPI ObserveWide(LPCWSTR message) {
    const DWORD saved_error = GetLastError();
    if (output_depth++ == 0 && message != nullptr && hoshimi::CollectionEnabled()) {
        constexpr size_t limit = hoshimi::wire::kNativeLogLimit / sizeof(wchar_t);
        const size_t length = wcsnlen_s(message, limit + 1);
        if (length != 0) {
            const auto copied = static_cast<uint32_t>((length > limit ? limit : length) * sizeof(wchar_t));
            hoshimi::CaptureNativeOutput(reinterpret_cast<const char*>(message), copied,
                hoshimi::NativeLogSource::DebugWide, length > limit, reinterpret_cast<uintptr_t>(_ReturnAddress()), collector_probe);
        }
    }
    SetLastError(saved_error);
    original_wide(message);
    --output_depth;
}

} // namespace

namespace hoshimi {

// Resolve public system APIs and batch-enable both hooks, sharing the existing MinHook instance.
uint32_t InstallNativeLogHooks() {
    if (installed) { return ERROR_SUCCESS; }
    const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    if (kernel == nullptr) { return GetLastError(); }
    auto* ansi = reinterpret_cast<void*>(GetProcAddress(kernel, "OutputDebugStringA"));
    auto* wide = reinterpret_cast<void*>(GetProcAddress(kernel, "OutputDebugStringW"));
    if (ansi == nullptr || wide == nullptr) { return ERROR_PROC_NOT_FOUND; }
    const auto initialized = MH_Initialize();
    if (initialized != MH_OK && initialized != MH_ERROR_ALREADY_INITIALIZED) { return ERROR_GEN_FAILURE; }
    code_page = GetACP();
    if (MH_CreateHook(ansi, reinterpret_cast<void*>(&ObserveAnsi), reinterpret_cast<void**>(&original_ansi)) != MH_OK) {
        return ERROR_NOT_SUPPORTED;
    }
    if (MH_CreateHook(wide, reinterpret_cast<void*>(&ObserveWide), reinterpret_cast<void**>(&original_wide)) != MH_OK) {
        MH_RemoveHook(ansi);
        return ERROR_NOT_SUPPORTED;
    }
    if (MH_QueueEnableHook(ansi) != MH_OK || MH_QueueEnableHook(wide) != MH_OK || MH_ApplyQueued() != MH_OK) {
        // A partially enabled hook must keep its trampoline; the loaded extension stays pinned.
        return ERROR_GEN_FAILURE;
    }
    installed = true;
    return ERROR_SUCCESS;
}

// Hook state and the encoding profile remain immutable once initialization starts the worker.
bool NativeLogHooksInstalled() { return installed; }

// A caller receives the encoding that Windows would apply to OutputDebugStringA.
uint32_t NativeLogCodePage() { return code_page; }

// Call the real API entry points once on the worker, keeping probes separate from target output.
void ProbeNativeLogHooks() {
    if (!installed) { return; }
    collector_probe = true;
    OutputDebugStringA("Hoshimi-EXT collector self-check A");
    OutputDebugStringW(L"Hoshimi-EXT collector self-check W");
    collector_probe = false;
}

// Generic development initialization does not advertise or install any system hook.
std::string NativeLogAdapterJson() {
    if (!installed) { return "null"; }
    return "{\"name\":\"windows.output_debug_string\",\"ansi_code_page\":" + std::to_string(code_page) +
        ",\"apis\":[\"OutputDebugStringA\",\"OutputDebugStringW\"]}";
}

} // namespace hoshimi
