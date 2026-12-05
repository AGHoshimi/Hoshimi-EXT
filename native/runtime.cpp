#include "hoshimi_ext.h"
#include "hoshimi_ext_wire.h"

#include <Windows.h>
#include <array>
#include <cstring>
#include <string>

namespace {

using namespace hoshimi::wire;

constexpr DWORD kWriteTimeoutMs = 2000;
constexpr wchar_t kPipePrefix[] = L"\\\\.\\pipe\\HoshimiEXT-";

struct Event {
    uint64_t sequence;
    uint64_t utc_filetime;
    int64_t qpc;
    DWORD thread_id;
    uint32_t length;
    char text[kTextLimit];
};

struct Runtime {
    SRWLOCK queue_lock = SRWLOCK_INIT;
    std::array<Event, kCapacity> events{};
    uint32_t head = 0;
    uint32_t count = 0;
    uint64_t sequence = 0;
    volatile LONG initialized = 0;
    volatile LONG enabled = 0;
    volatile LONG64 dropped = 0;
    HANDLE pipe = INVALID_HANDLE_VALUE;
    HANDLE stop = nullptr;
    HANDLE queued = nullptr;
    HANDLE worker = nullptr;
};

Runtime runtime;

// Read the capture flag without depending on cross-thread plain integer accesses.
bool IsEnabled() {
    return InterlockedCompareExchange(&runtime.enabled, 0, 0) != 0;
}

// Change capture state under the same lock used for final producer admission.
void SetEnabled(bool enabled) {
    AcquireSRWLockExclusive(&runtime.queue_lock);
    InterlockedExchange(&runtime.enabled, enabled ? 1 : 0);
    ReleaseSRWLockExclusive(&runtime.queue_lock);
}

// Cancel an outstanding operation and wait before its stack-owned OVERLAPPED disappears.
void CancelOperation(OVERLAPPED& operation) {
    CancelIoEx(runtime.pipe, &operation);
    DWORD ignored = 0;
    GetOverlappedResult(runtime.pipe, &operation, &ignored, TRUE);
}

struct PendingRead {
    OVERLAPPED operation{};
    bool pending = false;

    // Also join pending I/O when allocation or serialization unwinds the worker stack.
    ~PendingRead() {
        if (pending) {
            CancelOperation(operation);
        }
    }
};

// Write a complete buffer on the worker, bounding slow-collector backpressure.
bool WriteAll(const void* data, DWORD length) {
    const auto* bytes = static_cast<const char*>(data);
    HANDLE completed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (completed == nullptr) {
        return false;
    }
    DWORD sent = 0;
    bool success = true;
    while (sent < length) {
        OVERLAPPED operation{};
        operation.hEvent = completed;
        ResetEvent(completed);
        DWORD written = 0;
        if (!WriteFile(runtime.pipe, bytes + sent, length - sent, &written, &operation)) {
            if (GetLastError() != ERROR_IO_PENDING) {
                success = false;
                break;
            }
            const HANDLE waits[] = {runtime.stop, completed};
            if (WaitForMultipleObjects(2, waits, FALSE, kWriteTimeoutMs) != WAIT_OBJECT_0 + 1) {
                CancelOperation(operation);
                success = false;
                break;
            }
            if (!GetOverlappedResult(runtime.pipe, &operation, &written, FALSE)) {
                success = false;
                break;
            }
        }
        if (written == 0) {
            success = false;
            break;
        }
        sent += written;
    }
    CloseHandle(completed);
    return success;
}

// Serialize fixed-width frame headers; payloads are small UTF-8 JSON objects.
bool Send(uint16_t kind, uint64_t request_id, const std::string& payload) {
    const Header header{static_cast<uint32_t>(payload.size()), kWireVersion, kind, request_id};
    return WriteAll(&header, sizeof(header)) && WriteAll(payload.data(), header.size);
}

// Escape copied text only on the worker, keeping allocations out of the capture entry.
std::string Quote(const char* text, uint32_t length) {
    constexpr char hex[] = "0123456789abcdef";
    std::string result = "\"";
    for (uint32_t index = 0; index < length; ++index) {
        const auto value = static_cast<unsigned char>(text[index]);
        if (value == '"' || value == '\\') {
            result += '\\';
            result += static_cast<char>(value);
        } else if (value < 0x20) {
            result += "\\u00";
            result += hex[value >> 4];
            result += hex[value & 0x0f];
        } else {
            result += static_cast<char>(value);
        }
    }
    return result + '"';
}

// Produce the current queue state without exposing mutable native memory to the controller.
std::string Status() {
    AcquireSRWLockShared(&runtime.queue_lock);
    const auto count = runtime.count;
    const auto sequence = runtime.sequence;
    const auto enabled = IsEnabled();
    ReleaseSRWLockShared(&runtime.queue_lock);
    return "{\"capturing\":" + std::string(enabled ? "true" : "false") +
        ",\"queued\":" + std::to_string(count) + ",\"last_sequence\":" + std::to_string(sequence) +
        ",\"dropped_total\":" + std::to_string(InterlockedCompareExchange64(&runtime.dropped, 0, 0)) +
        ",\"queue_capacity\":" + std::to_string(kCapacity) +
        ",\"text_limit_bytes\":" + std::to_string(kTextLimit) + "}";
}

// Take one accepted event, resetting the notification only when the queue is empty.
bool Pop(Event& event) {
    AcquireSRWLockExclusive(&runtime.queue_lock);
    const bool available = runtime.count != 0;
    if (available) {
        event = runtime.events[runtime.head];
        runtime.head = (runtime.head + 1) % kCapacity;
        --runtime.count;
    }
    if (runtime.count == 0) {
        ResetEvent(runtime.queued);
    }
    ReleaseSRWLockExclusive(&runtime.queue_lock);
    return available;
}

// Drain a limited batch so incoming control requests are not starved by log traffic.
bool Drain(uint32_t limit) {
    Event event{};
    for (uint32_t index = 0; index < limit && Pop(event); ++index) {
        const auto payload = "{\"type\":\"diagnostic\",\"sequence\":" + std::to_string(event.sequence) +
            ",\"utc_filetime\":" + std::to_string(event.utc_filetime) +
            ",\"qpc\":" + std::to_string(event.qpc) +
            ",\"thread_id\":" + std::to_string(event.thread_id) +
            ",\"text\":" + Quote(event.text, event.length) +
            ",\"dropped_total\":" + std::to_string(InterlockedCompareExchange64(&runtime.dropped, 0, 0)) + "}";
        if (!Send(kEvent, 0, payload)) {
            return false;
        }
    }
    return true;
}

// Support only empty, versioned control requests; reject unsupported commands explicitly.
bool HandleCommand(const Header& header) {
    if (header.version != kWireVersion || header.size != 0 || header.request_id == 0) {
        Send(kError, header.request_id, "{\"code\":\"invalid_frame\"}");
        return false;
    }
    switch (header.kind) {
    case kStart:
        SetEnabled(true);
        break;
    case kStop:
        SetEnabled(false);
        if (!Drain(kCapacity)) {
            return false;
        }
        break;
    case kStatus:
        break;
    default:
        return Send(kError, header.request_id, "{\"code\":\"unsupported_command\"}");
    }
    return Send(kReply, header.request_id, Status());
}

// Multiplex commands and queued events while retaining all pending I/O storage until completion.
bool Run(HANDLE read_completed) {
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    if (!Send(kHello, 0, "{\"abi_version\":1,\"pid\":" + std::to_string(GetCurrentProcessId()) +
        ",\"qpc_frequency\":" + std::to_string(frequency.QuadPart) +
        ",\"capabilities\":[\"diagnostic.text\",\"collection.control\"],\"game_adapter\":null}")) {
        return false;
    }
    Header header{};
    DWORD received = 0;
    PendingRead pending_read;
    auto& read = pending_read.operation;
    read.hEvent = read_completed;
    auto& pending = pending_read.pending;
    bool success = true;
    while (WaitForSingleObject(runtime.stop, 0) == WAIT_TIMEOUT) {
        if (!pending) {
            ResetEvent(read_completed);
            DWORD count = 0;
            if (ReadFile(runtime.pipe, reinterpret_cast<char*>(&header) + received,
                static_cast<DWORD>(sizeof(header)) - received, &count, &read)) {
                if (count == 0) {
                    break;
                }
                received += count;
                if (received == sizeof(header)) {
                    if (!HandleCommand(header)) {
                        success = false;
                        break;
                    }
                    received = 0;
                }
                continue;
            }
            if (GetLastError() != ERROR_IO_PENDING) {
                break;
            }
            pending = true;
        }
        const HANDLE waits[] = {runtime.stop, read_completed, runtime.queued};
        const DWORD result = WaitForMultipleObjects(3, waits, FALSE, INFINITE);
        if (result == WAIT_OBJECT_0 + 1) {
            DWORD count = 0;
            pending = false;
            if (!GetOverlappedResult(runtime.pipe, &read, &count, FALSE) || count == 0) {
                break;
            }
            received += count;
            if (received == sizeof(header)) {
                if (!HandleCommand(header)) {
                    success = false;
                    break;
                }
                received = 0;
            }
        } else if (result == WAIT_OBJECT_0 + 2) {
            if (!Drain(32)) {
                success = false;
                break;
            }
        } else {
            break;
        }
    }
    return success;
}

// Confine allocation failures to the worker and disable collection on every exit path.
DWORD WINAPI Worker(void*) {
    HANDLE read_completed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD result = ERROR_NOT_ENOUGH_MEMORY;
    if (read_completed != nullptr) {
        try {
            result = Run(read_completed) ? ERROR_SUCCESS : ERROR_CONNECTION_ABORTED;
        } catch (...) {
            result = ERROR_NOT_ENOUGH_MEMORY;
            CancelIoEx(runtime.pipe, nullptr);
        }
        CloseHandle(read_completed);
    }
    SetEnabled(false);
    return result;
}

// Close initialization or joined-worker resources, never while the worker is still active.
void CloseResources() {
    if (runtime.worker != nullptr) { CloseHandle(runtime.worker); runtime.worker = nullptr; }
    if (runtime.pipe != INVALID_HANDLE_VALUE) { CloseHandle(runtime.pipe); runtime.pipe = INVALID_HANDLE_VALUE; }
    if (runtime.stop != nullptr) { CloseHandle(runtime.stop); runtime.stop = nullptr; }
    if (runtime.queued != nullptr) { CloseHandle(runtime.queued); runtime.queued = nullptr; }
}

} // namespace

// Keep C ABI and wire version separate so transport and exports can evolve independently.
uint32_t HoshimiExtGetAbiVersion(void) {
    return 1;
}

// The caller must serialize lifecycle calls and provide a readable, terminated local pipe name.
uint32_t HoshimiExtInitialize(const wchar_t* pipe_name) {
    if (pipe_name == nullptr) {
        return ERROR_INVALID_PARAMETER;
    }
    const size_t length = wcsnlen_s(pipe_name, 200);
    constexpr size_t prefix_length = (sizeof(kPipePrefix) / sizeof(wchar_t)) - 1;
    if (length <= prefix_length || length >= 200 || wcsncmp(pipe_name, kPipePrefix, prefix_length) != 0) {
        return ERROR_INVALID_NAME;
    }
    for (size_t index = prefix_length; index < length; ++index) {
        const auto value = pipe_name[index];
        if (!((value >= L'a' && value <= L'z') || (value >= L'A' && value <= L'Z') ||
            (value >= L'0' && value <= L'9') || value == L'-')) {
            return ERROR_INVALID_NAME;
        }
    }
    if (InterlockedCompareExchange(&runtime.initialized, 1, 0) != 0) {
        return ERROR_ALREADY_INITIALIZED;
    }
    // Wait for the local receiver to expose a connectable pipe instance.
    if (!WaitNamedPipeW(pipe_name, 2000)) {
        const DWORD error = GetLastError();
        InterlockedExchange(&runtime.initialized, 0);
        return error;
    }
    runtime.pipe = CreateFileW(pipe_name, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    if (runtime.pipe == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        InterlockedExchange(&runtime.initialized, 0);
        return error;
    }
    runtime.stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (runtime.stop == nullptr) {
        const DWORD error = GetLastError();
        CloseResources();
        InterlockedExchange(&runtime.initialized, 0);
        return error;
    }
    runtime.queued = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (runtime.queued == nullptr) {
        const DWORD error = GetLastError();
        CloseResources();
        InterlockedExchange(&runtime.initialized, 0);
        return error;
    }
    HMODULE pinned = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
        reinterpret_cast<LPCWSTR>(&runtime), &pinned)) {
        const DWORD error = GetLastError();
        CloseResources();
        InterlockedExchange(&runtime.initialized, 0);
        return error;
    }
    runtime.worker = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
    if (runtime.worker == nullptr) {
        const DWORD error = GetLastError();
        CloseResources();
        InterlockedExchange(&runtime.initialized, 0);
        return error;
    }
    return ERROR_SUCCESS;
}

// This is a normal-thread observation entry, not a VEH or fatal-exception-safe callback.
uint32_t HoshimiExtCaptureText(const char* text, uint32_t length) {
    if (text == nullptr || length == 0 || length > kTextLimit) {
        return ERROR_INVALID_PARAMETER;
    }
    if (!IsEnabled()) {
        return ERROR_NOT_READY;
    }
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, static_cast<int>(length), nullptr, 0) == 0) {
        return ERROR_NO_UNICODE_TRANSLATION;
    }
    if (!TryAcquireSRWLockExclusive(&runtime.queue_lock)) {
        InterlockedIncrement64(&runtime.dropped);
        return ERROR_RETRY;
    }
    DWORD result = ERROR_NOT_READY;
    if (IsEnabled()) {
        if (runtime.count == kCapacity) {
            InterlockedIncrement64(&runtime.dropped);
            result = ERROR_BUFFER_OVERFLOW;
        } else {
            auto& event = runtime.events[(runtime.head + runtime.count) % kCapacity];
            FILETIME now{};
            LARGE_INTEGER counter{};
            GetSystemTimePreciseAsFileTime(&now);
            QueryPerformanceCounter(&counter);
            event.sequence = ++runtime.sequence;
            event.utc_filetime = (static_cast<uint64_t>(now.dwHighDateTime) << 32) | now.dwLowDateTime;
            event.qpc = counter.QuadPart;
            event.thread_id = GetCurrentThreadId();
            event.length = length;
            std::memcpy(event.text, text, length);
            ++runtime.count;
            SetEvent(runtime.queued);
            result = ERROR_SUCCESS;
        }
    }
    ReleaseSRWLockExclusive(&runtime.queue_lock);
    return result;
}

// A timeout retains live resources, and the caller may retry shutdown without unloading the DLL.
uint32_t HoshimiExtShutdown(void) {
    if (InterlockedCompareExchange(&runtime.initialized, 0, 0) == 0) {
        return ERROR_NOT_READY;
    }
    if (runtime.worker == nullptr) {
        return ERROR_SUCCESS;
    }
    SetEnabled(false);
    SetEvent(runtime.stop);
    const DWORD waited = WaitForSingleObject(runtime.worker, 3000);
    if (waited != WAIT_OBJECT_0) {
        return waited == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError();
    }
    CloseResources();
    return ERROR_SUCCESS;
}
