#if defined(__linux__)

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <elf.h>
#include <fstream>
#include <phoenix/api.h>
#include <string>
#include <sys/mman.h>
#include <sys/ptrace.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include "runtime/syscalls.h"

namespace
{

constexpr long kRead = 0;
constexpr long kWrite = 1;
constexpr long kClose = 3;
constexpr long kFstat = 5;
constexpr long kExecve = 59;
constexpr long kOpenAt = 257;
constexpr long kReadlinkAt = 267;
constexpr long kAtCurrentDirectory = -100;
constexpr long kOpenCloseOnExec = 0x80000;
constexpr unsigned int kPathCapacity = 4096;
constexpr unsigned int kEnvironmentCapacity = 512;
constexpr unsigned int kArgumentCapacity = 256;
constexpr unsigned int kPreloadCapacity = 8192;

struct MapEntry {
    std::uintptr_t begin;
    std::uintptr_t end;
    unsigned long offset;
    std::string permissions;
    std::string path;
};

std::string proc_path(pid_t pid, const char *suffix)
{
    return "/proc/" + std::to_string(pid) + suffix;
}

bool read_link(const std::string &path, std::string *value)
{
    char buffer[kPathCapacity];
    const ssize_t size = ::readlink(path.c_str(), buffer, sizeof(buffer) - 1);
    if (size <= 0 || static_cast<std::size_t>(size) >= sizeof(buffer) - 1) {
        return false;
    }
    buffer[size] = '\0';
    *value = buffer;
    return true;
}

bool same_path(const std::string &left, const std::string &right)
{
    char left_real[kPathCapacity];
    char right_real[kPathCapacity];
    const char *left_value = realpath(left.c_str(), left_real);
    const char *right_value = realpath(right.c_str(), right_real);
    return left_value != nullptr && right_value != nullptr &&
           std::string(left_value) == std::string(right_value);
}

bool known_client_name(const std::string &path)
{
    const std::size_t separator = path.find_last_of('/');
    const std::string name = separator == std::string::npos ? path : path.substr(separator + 1);
    return name == "discord-phoenix" || name == "Discord" || name == "linux-x64.AppImage";
}

pid_t find_process(const char *expected)
{
    DIR *directory = opendir("/proc");
    if (directory == nullptr) {
        return -1;
    }
    while (dirent *entry = readdir(directory)) {
        char *end = nullptr;
        const long value = std::strtol(entry->d_name, &end, 10);
        if (end == entry->d_name || *end != '\0' || value <= 0 || value > INT32_MAX) {
            continue;
        }
        std::string executable;
        if (read_link(proc_path(static_cast<pid_t>(value), "/exe"), &executable) &&
            (expected == nullptr ? known_client_name(executable)
                                 : executable == expected || same_path(executable, expected))) {
            closedir(directory);
            return static_cast<pid_t>(value);
        }
    }
    closedir(directory);
    return -1;
}

bool read_maps(pid_t pid, std::vector<MapEntry> *maps)
{
    std::ifstream input(proc_path(pid, "/maps"));
    if (!input) {
        return false;
    }
    std::string line;
    while (std::getline(input, line)) {
        unsigned long begin = 0;
        unsigned long end = 0;
        unsigned long offset = 0;
        char permissions[5] = {};
        int path_offset = 0;
        const int fields = std::sscanf(line.c_str(), "%lx-%lx %4s %lx %*s %*s %n", &begin, &end,
                                       permissions, &offset, &path_offset);
        if (fields != 4 || path_offset == 0 || end <= begin) {
            continue;
        }
        maps->push_back({begin, end, offset, permissions, line.substr(path_offset)});
    }
    return !maps->empty();
}

const MapEntry *map_containing(const std::vector<MapEntry> &maps, std::uintptr_t address)
{
    for (const MapEntry &map : maps) {
        if (address >= map.begin && address < map.end) {
            return &map;
        }
    }
    return nullptr;
}

const MapEntry *matching_map(const MapEntry &local, const std::vector<MapEntry> &remote)
{
    for (const MapEntry &candidate : remote) {
        if (candidate.offset == local.offset && candidate.permissions == local.permissions &&
            !local.path.empty() &&
            (candidate.path == local.path || same_path(candidate.path, local.path))) {
            return &candidate;
        }
    }
    for (const MapEntry &candidate : remote) {
        if (!local.path.empty() &&
            (candidate.path == local.path || same_path(candidate.path, local.path))) {
            return &candidate;
        }
    }
    return nullptr;
}

std::uintptr_t relocated_address(std::uintptr_t local_address, const std::vector<MapEntry> &local,
                                 const std::vector<MapEntry> &remote)
{
    const MapEntry *local_map = map_containing(local, local_address);
    if (local_map == nullptr) {
        return 0;
    }
    const MapEntry *remote_map = matching_map(*local_map, remote);
    if (remote_map == nullptr) {
        return 0;
    }
    return remote_map->begin + (local_address - local_map->begin);
}

std::uintptr_t find_byte(const MapEntry &map, unsigned char byte)
{
    if (map.permissions.size() < 3 || map.permissions[2] != 'x') {
        return 0;
    }
    const auto *memory = reinterpret_cast<const unsigned char *>(map.begin);
    for (std::uintptr_t index = 0; index < map.end - map.begin; ++index) {
        if (memory[index] == byte) {
            return map.begin + index;
        }
    }
    return 0;
}

std::uintptr_t find_syscall_return(const MapEntry &map)
{
    if (map.permissions.size() < 3 || map.permissions[2] != 'x') {
        return 0;
    }
    const auto *memory = reinterpret_cast<const unsigned char *>(map.begin);
    for (std::uintptr_t index = 0; index + 2 < map.end - map.begin; ++index) {
        if (memory[index] == 0x0F && memory[index + 1] == 0x05 && memory[index + 2] == 0xC3) {
            return map.begin + index;
        }
    }
    return 0;
}

bool wait_for_stop(pid_t pid)
{
    int status = 0;
    return waitpid(pid, &status, __WALL) == pid && WIFSTOPPED(status);
}

bool already_attached(const std::vector<pid_t> &threads, pid_t tid)
{
    return std::find(threads.begin(), threads.end(), tid) != threads.end();
}

bool attach_all_threads(pid_t pid, std::vector<pid_t> *threads)
{
    DIR *directory = opendir(proc_path(pid, "/task").c_str());
    if (directory == nullptr) {
        return false;
    }
    bool success = true;
    while (dirent *entry = readdir(directory)) {
        char *end = nullptr;
        const long value = std::strtol(entry->d_name, &end, 10);
        if (end == entry->d_name || *end != '\0' || value <= 0 || value > INT32_MAX) {
            continue;
        }
        const pid_t tid = static_cast<pid_t>(value);
        if (already_attached(*threads, tid)) {
            continue;
        }
        if (ptrace(PTRACE_ATTACH, tid, nullptr, nullptr) != 0) {
            success = false;
            break;
        }
        threads->push_back(tid);
        if (!wait_for_stop(tid)) {
            success = false;
            break;
        }
    }
    closedir(directory);
    return success;
}

void detach_threads(const std::vector<pid_t> &threads)
{
    for (auto cursor = threads.rbegin(); cursor != threads.rend(); ++cursor) {
        (void)ptrace(PTRACE_DETACH, *cursor, nullptr, nullptr);
    }
}

bool poke(pid_t pid, std::uintptr_t address, long value)
{
    errno = 0;
    return ptrace(PTRACE_POKEDATA, pid, reinterpret_cast<void *>(address), value) == 0 &&
           errno == 0;
}

bool write_remote(pid_t pid, std::uintptr_t address, const void *data, std::size_t size)
{
    iovec local{const_cast<void *>(data), size};
    iovec remote{reinterpret_cast<void *>(address), size};
    if (process_vm_writev(pid, &local, 1, &remote, 1, 0) == static_cast<ssize_t>(size)) {
        return true;
    }
    const auto *bytes = static_cast<const unsigned char *>(data);
    for (std::size_t offset = 0; offset < size;) {
        long word = 0;
        const std::size_t count = std::min(sizeof(word), size - offset);
        std::memcpy(&word, bytes + offset, count);
        if (!poke(pid, address + offset, word)) {
            return false;
        }
        offset += count;
    }
    return true;
}

bool remote_mmap(pid_t pid, user_regs_struct *saved, std::uintptr_t syscall_gadget,
                 std::uintptr_t breakpoint, std::uintptr_t *result)
{
    user_regs_struct regs = *saved;
    const std::uintptr_t stack =
        (regs.rsp & ~static_cast<std::uintptr_t>(0xF)) - sizeof(std::uintptr_t);
    errno = 0;
    const long original_return = ptrace(PTRACE_PEEKDATA, pid, reinterpret_cast<void *>(stack), 0);
    if (errno != 0 || !poke(pid, stack, static_cast<long>(breakpoint))) {
        return false;
    }
    regs.rip = syscall_gadget;
    regs.rax = SYS_mmap;
    regs.rdi = 0;
    regs.rsi = 4096;
    regs.rdx = PROT_READ | PROT_WRITE;
    regs.r10 = MAP_PRIVATE | MAP_ANONYMOUS;
    regs.r8 = static_cast<unsigned long long>(-1);
    regs.r9 = 0;
    if (ptrace(PTRACE_SETREGS, pid, nullptr, &regs) != 0 ||
        ptrace(PTRACE_SYSCALL, pid, nullptr, nullptr) != 0 || !wait_for_stop(pid) ||
        ptrace(PTRACE_SYSCALL, pid, nullptr, nullptr) != 0 || !wait_for_stop(pid) ||
        ptrace(PTRACE_GETREGS, pid, nullptr, &regs) != 0) {
        (void)poke(pid, stack, original_return);
        return false;
    }
    *result = regs.rax;
    (void)poke(pid, stack, original_return);
    return ptrace(PTRACE_SETREGS, pid, nullptr, saved) == 0 &&
           *result < static_cast<std::uintptr_t>(-4095);
}

bool remote_call(pid_t pid, const user_regs_struct &saved, std::uintptr_t function,
                 std::uintptr_t breakpoint, std::uintptr_t first, std::uintptr_t second,
                 std::uintptr_t *result)
{
    user_regs_struct regs = saved;
    const std::uintptr_t stack =
        (regs.rsp & ~static_cast<std::uintptr_t>(0xF)) - sizeof(std::uintptr_t);
    errno = 0;
    const long original_return = ptrace(PTRACE_PEEKDATA, pid, reinterpret_cast<void *>(stack), 0);
    if (errno != 0 || !poke(pid, stack, static_cast<long>(breakpoint))) {
        return false;
    }
    regs.rip = function;
    regs.rsp = stack;
    regs.rdi = first;
    regs.rsi = second;
    regs.rdx = 0;
    int stop_status = 0;
    if (ptrace(PTRACE_SETREGS, pid, nullptr, &regs) != 0 ||
        ptrace(PTRACE_CONT, pid, nullptr, nullptr) != 0 ||
        waitpid(pid, &stop_status, __WALL) != pid || !WIFSTOPPED(stop_status) ||
        WSTOPSIG(stop_status) != SIGTRAP || ptrace(PTRACE_GETREGS, pid, nullptr, &regs) != 0) {
        (void)poke(pid, stack, original_return);
        return false;
    }
    *result = regs.rax;
    (void)poke(pid, stack, original_return);
    return ptrace(PTRACE_SETREGS, pid, nullptr, &saved) == 0;
}

bool inject_library(pid_t pid, const std::string &library, phoenix_status *status)
{
    if (ptrace(PTRACE_ATTACH, pid, nullptr, nullptr) != 0) {
        std::fprintf(stderr, "attach: ptrace attach failed: %s\n", std::strerror(errno));
        return false;
    }
    if (!wait_for_stop(pid)) {
        (void)ptrace(PTRACE_DETACH, pid, nullptr, nullptr);
        return false;
    }
    bool success = false;
    std::vector<pid_t> attached_threads = {pid};
    user_regs_struct saved{};
    const bool saved_registers = ptrace(PTRACE_GETREGS, pid, nullptr, &saved) == 0;
    std::vector<MapEntry> local_maps;
    std::vector<MapEntry> remote_maps;
    void *local_dlopen = dlsym(RTLD_DEFAULT, "dlopen");
    void *local_mmap = dlsym(RTLD_DEFAULT, "mmap");
    const bool maps_ready = read_maps(getpid(), &local_maps) && read_maps(pid, &remote_maps);
    if (saved_registers && local_dlopen != nullptr && local_mmap != nullptr && maps_ready) {
        const std::uintptr_t dlopen_address = relocated_address(
            reinterpret_cast<std::uintptr_t>(local_dlopen), local_maps, remote_maps);
        const MapEntry *mmap_map =
            map_containing(local_maps, reinterpret_cast<std::uintptr_t>(local_mmap));
        const MapEntry *dlopen_map =
            map_containing(local_maps, reinterpret_cast<std::uintptr_t>(local_dlopen));
        const std::uintptr_t local_syscall =
            mmap_map == nullptr ? 0 : find_syscall_return(*mmap_map);
        const std::uintptr_t local_breakpoint =
            dlopen_map == nullptr ? 0 : find_byte(*dlopen_map, 0xCC);
        const std::uintptr_t syscall_address =
            relocated_address(local_syscall, local_maps, remote_maps);
        const std::uintptr_t breakpoint =
            relocated_address(local_breakpoint, local_maps, remote_maps);
        std::uintptr_t remote_path = 0;
        const bool allocated = dlopen_address != 0 && syscall_address != 0 && breakpoint != 0 &&
                               remote_mmap(pid, &saved, syscall_address, breakpoint, &remote_path);
        const bool written =
            allocated && write_remote(pid, remote_path, library.c_str(), library.size() + 1);
        if (written) {
            std::uintptr_t handle = 0;
            success = remote_call(pid, saved, dlopen_address, breakpoint, remote_path,
                                  RTLD_NOW | RTLD_GLOBAL, &handle) &&
                      handle != 0;
            if (success) {
                void *local_handle = dlopen(library.c_str(), RTLD_NOW | RTLD_LOCAL);
                void *local_initialize = local_handle == nullptr
                                             ? nullptr
                                             : dlsym(local_handle, "phoenix_initialize_attached");
                void *local_abi = local_handle == nullptr
                                      ? nullptr
                                      : dlsym(local_handle, "phoenix_get_abi_version");
                std::vector<MapEntry> loaded_local;
                std::vector<MapEntry> loaded_remote;
                if (local_initialize != nullptr && local_abi != nullptr &&
                    read_maps(getpid(), &loaded_local) && read_maps(pid, &loaded_remote)) {
                    const std::uintptr_t remote_initialize =
                        relocated_address(reinterpret_cast<std::uintptr_t>(local_initialize),
                                          loaded_local, loaded_remote);
                    const std::uintptr_t remote_abi = relocated_address(
                        reinterpret_cast<std::uintptr_t>(local_abi), loaded_local, loaded_remote);
                    std::uintptr_t raw_status = PHOENIX_STATUS_HOOK_FAILED;
                    const bool all_stopped = attach_all_threads(pid, &attached_threads);
                    std::uintptr_t abi_value = 0;
                    const bool abi_called =
                        all_stopped && remote_abi != 0 &&
                        remote_call(pid, saved, remote_abi, breakpoint, 0, 0, &abi_value);
                    const bool called =
                        abi_called && abi_value == PHOENIX_ABI_VERSION && remote_initialize != 0 &&
                        remote_call(pid, saved, remote_initialize, breakpoint, 0, 0, &raw_status);
                    if (called) {
                        *status = static_cast<phoenix_status>(raw_status);
                        success = *status == PHOENIX_STATUS_OK;
                    } else {
                        success = false;
                    }
                } else {
                    success = false;
                }
                if (local_handle != nullptr) {
                    dlclose(local_handle);
                }
            }
        }
    }
    if (saved_registers) {
        (void)ptrace(PTRACE_SETREGS, pid, nullptr, &saved);
    }
    detach_threads(attached_threads);
    return success;
}

using phoenix::runtime::system_call;

void write_text(const char *text)
{
    (void)system_call(kWrite, 1, reinterpret_cast<long>(text), phoenix::runtime::text_length(text));
}

void write_failure(const char *text)
{
    phoenix::runtime::write_error("error: ");
    phoenix::runtime::write_error(text);
    phoenix::runtime::write_error("\n");
}

bool append_text(char *destination, unsigned int capacity, const char *source)
{
    unsigned int start = static_cast<unsigned int>(phoenix::runtime::text_length(destination));
    unsigned int index = 0;
    while (source[index] != '\0') {
        if (start + index + 1 >= capacity) {
            return false;
        }
        destination[start + index] = source[index];
        ++index;
    }
    destination[start + index] = '\0';
    return true;
}

bool has_preload_separator(const char *text)
{
    while (*text != '\0') {
        if (*text == ':' || *text == ' ' || *text == '\t' || *text == '\r' || *text == '\n') {
            return true;
        }
        ++text;
    }
    return false;
}

bool read_image(const char *path, bool library, bool *appimage)
{
    const long file = system_call(kOpenAt, kAtCurrentDirectory, reinterpret_cast<long>(path),
                                  kOpenCloseOnExec, 0);
    if (file < 0) {
        write_failure("could not open an input file");
        return false;
    }
    struct stat status{};
    Elf64_Ehdr header{};
    const bool valid =
        system_call(kFstat, file, reinterpret_cast<long>(&status)) == 0 &&
        system_call(kRead, file, reinterpret_cast<long>(&header), sizeof(header)) == sizeof(header);
    (void)system_call(kClose, file);
    if (!valid || std::memcmp(header.e_ident, ELFMAG, SELFMAG) != 0 ||
        header.e_ident[EI_CLASS] != ELFCLASS64 || header.e_ident[EI_DATA] != ELFDATA2LSB ||
        header.e_machine != EM_X86_64 ||
        (library ? header.e_type != ET_DYN
                 : (header.e_type != ET_DYN && header.e_type != ET_EXEC))) {
        write_failure("input is not a compatible Linux x86_64 ELF image");
        return false;
    }
    if (!library && ((status.st_mode & (S_ISUID | S_ISGID)) != 0 ||
                     (status.st_mode & (S_IXUSR | S_IXGRP | S_IXOTH)) == 0)) {
        write_failure("client must be executable and have no set-ID bits");
        return false;
    }
    *appimage = header.e_ident[8] == 'A' && header.e_ident[9] == 'I' && header.e_ident[10] == 2;
    return true;
}

void usage()
{
    write_text("Usage: phoenix-loader [--discord <AppImage|ELF>] [options] [-- client arguments]\n"
               "  --library <PATH>    libphoenix.so (default: beside the loader)\n"
               "  --extract-and-run   Extract the AppImage without FUSE\n"
               "  --check             Validate ELF inputs without launching\n"
               "  --pid <PID>         Select a specific running client\n"
               "  --help              Show this help\n"
               "The default attaches to a detected client or launches the --discord client.\n");
}

int run(int argc, char **argv, char **environment)
{
    const char *client = nullptr;
    const char *library = nullptr;
    pid_t requested_pid = -1;
    bool extract = false;
    bool check = false;
    int arguments_begin = argc;
    for (int index = 1; index < argc; ++index) {
        const char *argument = argv[index];
        if (phoenix::runtime::text_equal(argument, "--help") ||
            phoenix::runtime::text_equal(argument, "-h")) {
            usage();
            return 0;
        }
        if (phoenix::runtime::text_equal(argument, "--")) {
            arguments_begin = index + 1;
            break;
        }
        if (phoenix::runtime::text_equal(argument, "--discord") ||
            phoenix::runtime::text_equal(argument, "--library")) {
            if (++index == argc) {
                write_failure("option requires a path");
                return 1;
            }
            if (phoenix::runtime::text_equal(argument, "--discord")) {
                client = argv[index];
            } else {
                library = argv[index];
            }
        } else if (phoenix::runtime::text_equal(argument, "--extract-and-run")) {
            extract = true;
        } else if (phoenix::runtime::text_equal(argument, "--check")) {
            check = true;
        } else if (phoenix::runtime::text_equal(argument, "--pid")) {
            if (++index == argc) {
                write_failure("--pid requires a numeric process ID");
                return 1;
            }
            char *end = nullptr;
            const long value = std::strtol(argv[index], &end, 10);
            if (end == argv[index] || *end != '\0' || value <= 0 || value > INT32_MAX) {
                write_failure("--pid requires a numeric process ID");
                return 1;
            }
            requested_pid = static_cast<pid_t>(value);
        } else {
            write_failure("unknown option (use --help)");
            return 1;
        }
    }
    char default_library[kPathCapacity];
    if (library == nullptr) {
        const long size =
            system_call(kReadlinkAt, kAtCurrentDirectory, reinterpret_cast<long>("/proc/self/exe"),
                        reinterpret_cast<long>(default_library), sizeof(default_library) - 1);
        if (size <= 0 || static_cast<unsigned long>(size) >= sizeof(default_library) - 1) {
            write_failure("could not determine the loader directory");
            return 1;
        }
        default_library[size] = '\0';
        unsigned int separator = static_cast<unsigned int>(size);
        while (separator != 0 && default_library[separator - 1] != '/') {
            --separator;
        }
        default_library[separator] = '\0';
        if (!append_text(default_library, sizeof(default_library), "libphoenix.so")) {
            write_failure("loader path is too long");
            return 1;
        }
        library = default_library;
    }
    if (has_preload_separator(library)) {
        write_failure("library path cannot contain whitespace or colons");
        return 1;
    }
    bool appimage = false;
    bool ignored_appimage = false;
    if ((client != nullptr && !read_image(client, false, &appimage)) ||
        !read_image(library, true, &ignored_appimage)) {
        return 1;
    }
    if (extract && (client == nullptr || !appimage)) {
        write_failure("--extract-and-run requires a type-2 AppImage");
        return 1;
    }
    if (check && client == nullptr) {
        write_failure("--check requires --discord <AppImage|ELF>");
        return 1;
    }
    if (check) {
        write_text(
            "[phoenix] Loader inputs are valid (library ABI and client profile unchecked).\n");
        return 0;
    }

    const pid_t running_pid = requested_pid > 0 ? requested_pid : find_process(client);
    if (running_pid > 0) {
        phoenix_status status = PHOENIX_STATUS_HOOK_FAILED;
        if (!inject_library(running_pid, library, &status)) {
            if (status == PHOENIX_STATUS_UNSUPPORTED_CLIENT) {
                write_failure("the running client is not supported");
            } else if (status == PHOENIX_STATUS_PROFILE_MISMATCH) {
                write_failure("the running client did not match the hook profile");
            } else {
                write_failure("could not inject or initialize libphoenix.so");
            }
            return 3;
        }
        write_text("Pisscord attached successfully.\n");
        return 0;
    }
    if (client == nullptr) {
        write_failure("--discord <AppImage|ELF> is required when no client is running");
        return 1;
    }

    const char *previous = phoenix::runtime::environment_value(environment, "LD_PRELOAD");
    if (previous == nullptr) {
        previous = "";
    }
    char preload[kPreloadCapacity] = "LD_PRELOAD=";
    char previous_entry[kPreloadCapacity] = "PHOENIX_PREVIOUS_PRELOAD=";
    char target[kPathCapacity + 16] = "PHOENIX_TARGET=";
    if (!append_text(preload, sizeof(preload), library) ||
        (*previous != '\0' && (!append_text(preload, sizeof(preload), ":") ||
                               !append_text(preload, sizeof(preload), previous))) ||
        !append_text(previous_entry, sizeof(previous_entry), previous) ||
        !append_text(target, sizeof(target), appimage ? "@appimage" : client)) {
        write_failure("environment is too large");
        return 1;
    }

    char *new_environment[kEnvironmentCapacity];
    unsigned int environment_count = 0;
    for (unsigned int index = 0; environment[index] != nullptr; ++index) {
        if (phoenix::runtime::text_starts_with(environment[index], "LD_PRELOAD=") ||
            phoenix::runtime::text_starts_with(environment[index], "PHOENIX_TARGET=") ||
            phoenix::runtime::text_starts_with(environment[index], "PHOENIX_PREVIOUS_PRELOAD=") ||
            phoenix::runtime::text_starts_with(environment[index], "APPIMAGE_EXTRACT_AND_RUN=")) {
            continue;
        }
        if (environment_count + 5 >= kEnvironmentCapacity) {
            write_failure("too many environment variables");
            return 1;
        }
        new_environment[environment_count++] = environment[index];
    }
    new_environment[environment_count++] = preload;
    new_environment[environment_count++] = previous_entry;
    new_environment[environment_count++] = target;
    char extract_entry[] = "APPIMAGE_EXTRACT_AND_RUN=1";
    if (extract) {
        new_environment[environment_count++] = extract_entry;
    }
    new_environment[environment_count] = nullptr;

    char *client_arguments[kArgumentCapacity];
    unsigned int argument_count = 0;
    client_arguments[argument_count++] = const_cast<char *>(client);
    for (int index = arguments_begin; index < argc; ++index) {
        if (argument_count + 1 >= kArgumentCapacity) {
            write_failure("too many client arguments");
            return 1;
        }
        client_arguments[argument_count++] = argv[index];
    }
    client_arguments[argument_count] = nullptr;
    (void)system_call(kExecve, reinterpret_cast<long>(client),
                      reinterpret_cast<long>(client_arguments),
                      reinterpret_cast<long>(new_environment));
    write_failure("could not launch the client");
    return 126;
}

} // namespace

int main(int argc, char **argv)
{
    return run(argc, argv, environ);
}

#endif // defined(__linux__)
