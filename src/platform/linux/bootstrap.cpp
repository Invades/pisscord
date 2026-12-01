#if defined(__linux__)

#include <phoenix/api.h>

#include "platform/linux/runtime.h"
#include "runtime/syscalls.h"

namespace
{

constexpr long kReadlinkAt = 267;
constexpr long kAtCurrentDirectory = -100;
constexpr long kExitGroup = 231;
constexpr unsigned int kPathCapacity = 4096;

const char *base_name(const char *path)
{
    const char *result = path;
    while (*path != '\0') {
        if (*path++ == '/') {
            result = path;
        }
    }
    return result;
}

bool is_target(char **environment)
{
    const char *target = phoenix::runtime::environment_value(environment, "PHOENIX_TARGET");
    if (target == nullptr) {
        return false;
    }
    char executable[kPathCapacity];
    const long size = phoenix::runtime::system_call(
        kReadlinkAt, kAtCurrentDirectory, reinterpret_cast<long>("/proc/self/exe"),
        reinterpret_cast<long>(executable), sizeof(executable) - 1);
    if (size <= 0 || static_cast<unsigned long>(size) >= sizeof(executable) - 1) {
        return false;
    }
    executable[size] = '\0';
    if (phoenix::runtime::text_equal(target, "@appimage")) {
        return phoenix::runtime::text_equal(base_name(executable), "discord-phoenix");
    }
    return phoenix::runtime::text_equal(executable, target);
}

void copy_value(char *destination, const char *source)
{
    unsigned long index = 0;
    while (source[index] != '\0') {
        destination[index] = source[index];
        ++index;
    }
    destination[index] = '\0';
}

void scrub_environment(char **environment)
{
    const char *previous =
        phoenix::runtime::environment_value(environment, "PHOENIX_PREVIOUS_PRELOAD");
    if (previous == nullptr) {
        previous = "";
    }
    unsigned int output = 0;
    for (unsigned int index = 0; environment[index] != nullptr; ++index) {
        char *entry = environment[index];
        if (phoenix::runtime::text_starts_with(entry, "LD_PRELOAD=")) {
            if (*previous == '\0') {
                continue;
            }
            copy_value(entry + sizeof("LD_PRELOAD=") - 1, previous);
        }
        if (phoenix::runtime::text_starts_with(entry, "PHOENIX_TARGET=") ||
            phoenix::runtime::text_starts_with(entry, "PHOENIX_PREVIOUS_PRELOAD=")) {
            continue;
        }
        environment[output++] = entry;
    }
    environment[output] = nullptr;
}

void fail(phoenix_status status)
{
    const char *reason = "[phoenix] Dobby hook initialization failed.\n";
    if (status == PHOENIX_STATUS_UNSUPPORTED_CLIENT) {
        reason = "[phoenix] unsupported Discord Phoenix build.\n";
    } else if (status == PHOENIX_STATUS_PROFILE_MISMATCH) {
        reason = "[phoenix] Discord Phoenix code does not match the hook profile.\n";
    } else if (status == PHOENIX_STATUS_THREAD_QUIESCE_FAILED) {
        reason = "[phoenix] Startup hook requires a single-threaded client.\n";
    }
    phoenix::runtime::write_error(reason);
    (void)phoenix::runtime::system_call(kExitGroup, 70);
    for (;;) {
    }
}

extern "C" void phoenix_bootstrap(int, char **, char **environment)
{
    if (!is_target(environment)) {
        return;
    }
    phoenix::platform::set_startup_context(environment);
    scrub_environment(environment);
    const phoenix_status status = phoenix_initialize();
    if (status != PHOENIX_STATUS_OK) {
        fail(status);
    }
    phoenix::runtime::write_error("[phoenix] Dobby hook installed (linux x86_64).\n");
}

using Initializer = void (*)(int, char **, char **);
__attribute__((section(".init_array"), used)) Initializer g_bootstrap = phoenix_bootstrap;

} // namespace

#endif // defined(__linux__)
