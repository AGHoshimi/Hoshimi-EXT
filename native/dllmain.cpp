#include <Windows.h>

// Runtime initialization is explicit; do not start work while holding the loader lock.
BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID) {
    return TRUE;
}
