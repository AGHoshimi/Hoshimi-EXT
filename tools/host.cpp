#include "hoshimi_ext.h"
#include "hoshimi_ext_wire.h"

#include <Windows.h>
#include <bcrypt.h>
#include <sddl.h>
#include <array>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace {

using namespace hoshimi::wire;

class Handle {
public:
    HANDLE value = INVALID_HANDLE_VALUE;

    explicit Handle(HANDLE handle = INVALID_HANDLE_VALUE) : value(handle) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;

    // Close each resource when its owning scope ends.
    ~Handle() {
        if (value != INVALID_HANDLE_VALUE && value != nullptr) {
            CloseHandle(value);
        }
    }
};

// Preserve the concrete Win32 error before any cleanup can replace GetLastError.
void Check(bool success, const char* operation) {
    if (!success) {
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), operation);
    }
}

// Exported functions return Win32 codes directly; thread-local last error is unrelated.
void CheckNative(uint32_t code, const char* operation) {
    if (code != ERROR_SUCCESS) {
        throw std::system_error(static_cast<int>(code), std::system_category(), operation);
    }
}

// Encode random session identities and SHA-256 bytes without another runtime dependency.
std::string Hex(const unsigned char* data, size_t size) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result;
    result.reserve(size * 2);
    for (size_t index = 0; index < size; ++index) {
        result += digits[data[index] >> 4];
        result += digits[data[index] & 15];
    }
    return result;
}

// Give every host run its own pipe and log, using Windows' system random provider.
std::string SessionID() {
    std::array<unsigned char, 16> bytes{};
    if (BCryptGenRandom(nullptr, bytes.data(), static_cast<ULONG>(bytes.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) {
        throw std::runtime_error("BCryptGenRandom failed");
    }
    return Hex(bytes.data(), bytes.size());
}

// Restrict this local development pipe to its current Windows account and SYSTEM.
std::wstring PipeSDDL() {
    Handle token;
    Check(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token.value) != FALSE, "OpenProcessToken");
    DWORD size = 0;
    GetTokenInformation(token.value, TokenUser, nullptr, 0, &size);
    std::vector<unsigned char> buffer(size);
    Check(GetTokenInformation(token.value, TokenUser, buffer.data(), size, &size) != FALSE, "GetTokenInformation");
    LPWSTR sid = nullptr;
    Check(ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid, &sid) != FALSE, "ConvertSidToStringSidW");
    const std::wstring result = std::wstring(L"D:P(A;;GA;;;SY)(A;;GA;;;") + sid + L")";
    LocalFree(sid);
    return result;
}

// Cancel and join an operation before releasing its stack-owned OVERLAPPED and completion event.
DWORD Finish(HANDLE handle, OVERLAPPED& operation) {
    const DWORD waited = WaitForSingleObject(operation.hEvent, 5000);
    if (waited != WAIT_OBJECT_0) {
        const DWORD error = waited == WAIT_TIMEOUT ? ERROR_TIMEOUT : GetLastError();
        CancelIoEx(handle, &operation);
        DWORD ignored = 0;
        GetOverlappedResult(handle, &operation, &ignored, TRUE);
        CheckNative(error, "pipe I/O wait");
    }
    DWORD transferred = 0;
    Check(GetOverlappedResult(handle, &operation, &transferred, FALSE) != FALSE, "GetOverlappedResult");
    return transferred;
}

// Transfer an exact frame segment with a bounded wait, including legal partial reads.
void Transfer(HANDLE pipe, void* buffer, DWORD size, bool writing) {
    Handle completed(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    Check(completed.value != nullptr, "CreateEventW");
    auto* bytes = static_cast<unsigned char*>(buffer);
    DWORD offset = 0;
    while (offset < size) {
        OVERLAPPED operation{};
        operation.hEvent = completed.value;
        ResetEvent(completed.value);
        DWORD transferred = 0;
        const BOOL ready = writing
            ? WriteFile(pipe, bytes + offset, size - offset, &transferred, &operation)
            : ReadFile(pipe, bytes + offset, size - offset, &transferred, &operation);
        if (!ready) {
            Check(GetLastError() == ERROR_IO_PENDING, writing ? "WriteFile" : "ReadFile");
            transferred = Finish(pipe, operation);
        }
        if (transferred == 0) {
            throw std::runtime_error("pipe closed during frame transfer");
        }
        offset += transferred;
    }
}

// Escape metadata for JSONL; native payload objects are already serialized by this process' DLL.
std::string Quote(const std::string& text) {
    constexpr char digits[] = "0123456789abcdef";
    std::string result = "\"";
    for (const unsigned char value : text) {
        if (value == '"' || value == '\\') {
            result += '\\';
            result += static_cast<char>(value);
        } else if (value < 0x20) {
            result += "\\u00";
            result += digits[value >> 4];
            result += digits[value & 15];
        } else {
            result += static_cast<char>(value);
        }
    }
    return result + '"';
}

// Record the identity of the DLL actually loaded alongside this development host.
std::string DLLHash() {
    std::array<wchar_t, 32768> path{};
    const DWORD length = GetModuleFileNameW(GetModuleHandleW(L"HoshimiExt.dll"), path.data(), static_cast<DWORD>(path.size()));
    Check(length != 0 && length < path.size(), "GetModuleFileNameW");
    Handle file(CreateFileW(path.data(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
    Check(file.value != INVALID_HANDLE_VALUE, "open loaded DLL");
    LARGE_INTEGER size{};
    Check(GetFileSizeEx(file.value, &size) != FALSE, "GetFileSizeEx");
    if (size.QuadPart <= 0 || size.QuadPart > 32 * 1024 * 1024) {
        throw std::runtime_error("unexpected development DLL size");
    }
    std::vector<unsigned char> data(static_cast<size_t>(size.QuadPart));
    DWORD received = 0;
    Check(ReadFile(file.value, data.data(), static_cast<DWORD>(data.size()), &received, nullptr) != FALSE, "read loaded DLL");
    if (received != data.size()) {
        throw std::runtime_error("incomplete development DLL read");
    }
    std::array<unsigned char, 32> digest{};
    if (BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, data.data(), received, digest.data(), static_cast<ULONG>(digest.size())) < 0) {
        throw std::runtime_error("BCryptHash failed");
    }
    return Hex(digest.data(), digest.size());
}

class Session {
public:
    Handle pipe;
    Handle log;
    std::string id;
    uint64_t request = 0;
    uint64_t events = 0;

    // Open an exclusive local pipe and a new log; this host never opens another process.
    Session(const std::filesystem::path& output, const std::string& session_id) : id(session_id) {
        const std::wstring name = L"\\\\.\\pipe\\HoshimiEXT-" + std::wstring(id.begin(), id.end());
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        Check(ConvertStringSecurityDescriptorToSecurityDescriptorW(PipeSDDL().c_str(), SDDL_REVISION_1, &descriptor, nullptr) != FALSE, "pipe security descriptor");
        SECURITY_ATTRIBUTES security{sizeof(security), descriptor, FALSE};
        pipe.value = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE | PIPE_REJECT_REMOTE_CLIENTS, 1, 65536, 65536, 0, &security);
        const DWORD pipe_error = pipe.value == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
        LocalFree(descriptor);
        CheckNative(pipe_error, "CreateNamedPipeW");
        std::filesystem::create_directories(output);
        log.value = CreateFileW((output / (id + ".jsonl")).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, 0, nullptr);
        Check(log.value != INVALID_HANDLE_VALUE, "create session log");
        CheckNative(HoshimiExtInitialize(name.c_str()), "HoshimiExtInitialize");
        Handle completed(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        Check(completed.value != nullptr, "CreateEventW");
        OVERLAPPED connection{};
        connection.hEvent = completed.value;
        if (!ConnectNamedPipe(pipe.value, &connection)) {
            const DWORD error = GetLastError();
            if (error == ERROR_IO_PENDING) {
                Finish(pipe.value, connection);
            } else {
                CheckNative(error == ERROR_PIPE_CONNECTED ? ERROR_SUCCESS : error, "ConnectNamedPipe");
            }
        }
        ULONG peer = 0;
        Check(GetNamedPipeClientProcessId(pipe.value, &peer) != FALSE, "GetNamedPipeClientProcessId");
        if (peer != GetCurrentProcessId()) {
            throw std::runtime_error("unexpected development pipe peer");
        }
    }

    // Append one JSON line and propagate disk errors instead of treating queue admission as persistence.
    void Record(const std::string& direction, const std::string& data) {
        FILETIME now{};
        GetSystemTimePreciseAsFileTime(&now);
        const auto time = (static_cast<uint64_t>(now.dwHighDateTime) << 32) | now.dwLowDateTime;
        const auto line = "{\"session_id\":" + Quote(id) + ",\"observed_filetime\":" + std::to_string(time) +
            ",\"direction\":" + Quote(direction) + ",\"data\":" + data + "}\n";
        DWORD written = 0;
        Check(WriteFile(log.value, line.data(), static_cast<DWORD>(line.size()), &written, nullptr) != FALSE, "write session log");
        if (written != line.size()) {
            throw std::runtime_error("incomplete session log write");
        }
    }

    // Validate bounded native framing and persist the actual payload before returning to the caller.
    Header Receive() {
        Header header{};
        Transfer(pipe.value, &header, sizeof(header), false);
        if (header.version != kWireVersion || header.size == 0 || header.size > kMaxPayload) {
            throw std::runtime_error("invalid native frame header");
        }
        std::string payload(header.size, '\0');
        Transfer(pipe.value, payload.data(), header.size, false);
        if (payload.front() != '{' || payload.back() != '}' ||
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, payload.data(), static_cast<int>(payload.size()), nullptr, 0) == 0) {
            throw std::runtime_error("invalid native payload encoding");
        }
        if (header.kind == kEvent) {
            if (header.request_id != 0) {
                throw std::runtime_error("event has a nonzero request id");
            }
            ++events;
        }
        Record("native", "{\"kind\":" + std::to_string(header.kind) + ",\"request_id\":" + std::to_string(header.request_id) + ",\"payload\":" + payload + "}");
        return header;
    }

    // Await a correlated reply while continuing to receive events accepted before the command.
    void Command(uint16_t kind) {
        Header header{0, kWireVersion, kind, ++request};
        Transfer(pipe.value, &header, sizeof(header), true);
        Record("controller", "{\"kind\":" + std::to_string(kind) + ",\"request_id\":" + std::to_string(request) + "}");
        Header reply{};
        do {
            reply = Receive();
        } while (reply.kind == kEvent);
        if (reply.kind != kReply || reply.request_id != request) {
            throw std::runtime_error("native command failed or reply did not match");
        }
    }
};

// Exercise the same public ABI and transport that a future Go/Python controller will use.
int Run(const std::filesystem::path& output) {
    if (!output.is_absolute()) {
        throw std::runtime_error("output directory must be absolute");
    }
    if (HoshimiExtGetAbiVersion() != 1) {
        throw std::runtime_error("unsupported DLL ABI");
    }
    const auto identity = SessionID();
    Session session(output, identity);
    session.Record("session", "{\"mode\":\"cpp_host\",\"pid\":" + std::to_string(GetCurrentProcessId()) + ",\"dll_sha256\":" + Quote(DLLHash()) + "}");
    const auto hello = session.Receive();
    if (hello.kind != kHello || hello.request_id != 0) {
        throw std::runtime_error("first native frame is not a hello");
    }
    session.Command(kStart);
    constexpr char message[] = u8"Hoshimi-EXT native diagnostic / 中文 / \"quoted\"\nsecond line";
    CheckNative(HoshimiExtCaptureText(message, sizeof(message) - 1), "HoshimiExtCaptureText");
    session.Command(kStop);
    if (session.events != 1 || HoshimiExtCaptureText("disabled", 8) != ERROR_NOT_READY) {
        throw std::runtime_error("collection did not drain and stop");
    }
    session.Command(kStatus);
    CheckNative(HoshimiExtShutdown(), "HoshimiExtShutdown");
    session.Record("session", "{\"result\":\"completed\",\"received_events\":1}");
    Check(FlushFileBuffers(session.log.value) != FALSE, "FlushFileBuffers");
    std::wcout << L"C++ host captured one native event.\nLog: " << (output / (identity + ".jsonl")) << L'\n';
    return 0;
}

} // namespace

// This development executable loads only its adjacent DLL and finishes after one observation.
int wmain(int argc, wchar_t* argv[]) {
    try {
        if (argc == 1) {
            return Run(L"E:\\Hoshimi-Temp\\Hoshimi-EXT\\sessions");
        }
        if (argc == 3 && std::wstring(argv[1]) == L"-out") {
            return Run(argv[2]);
        }
        std::wcerr << L"Usage: HoshimiExtHost.exe [-out <absolute session directory>]\n";
        return 1;
    } catch (const std::exception& error) {
        HoshimiExtShutdown();
        std::cerr << "Hoshimi-EXT: " << error.what() << '\n';
        return 1;
    }
}
