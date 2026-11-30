#include <Windows.h>

#include <phoenix/api.h>

#include "platform/platform.h"

namespace
{
void CALLBACK initialize_apc(ULONG_PTR)
{
    (void)phoenix_initialize();
}
} // namespace

extern "C" BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        phoenix::platform::set_host_image(GetModuleHandleW(nullptr));

        if (QueueUserAPC(initialize_apc, GetCurrentThread(), 0) == 0) {
            return FALSE;
        }
    }
    return TRUE;
}
