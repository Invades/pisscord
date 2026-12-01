#if defined(__linux__)

#include "platform/linux/runtime.h"

#include <cstdint>
#include <cstring>
#include <elf.h>
#include <link.h>
#include <phoenix/api.h>
#include <sys/auxv.h>

#include "hooks/access_gate.h"
#include "hooks/inline_hook.h"
#include "platform/pattern.h"
#include "platform/platform.h"
#include "runtime/syscalls.h"

namespace phoenix::platform
{
namespace
{

constexpr long kClose = 3;
constexpr long kOpenAt = 257;
constexpr long kGetDirectoryEntries = 217;
constexpr long kAtCurrentDirectory = -100;
constexpr long kOpenDirectory = 0x10000;
constexpr long kOpenCloseOnExec = 0x80000;

const Elf64_Phdr *g_program_headers;
unsigned long g_program_header_count;
std::uintptr_t g_image_base;
hooks::InlineHook g_access_hook;
unsigned int g_lifecycle_lock;
bool g_initialized;
bool g_live_attach;
phoenix_status g_result = PHOENIX_STATUS_INITIALIZATION_IN_PROGRESS;

struct LinuxDirectoryEntry64 {
    std::uint64_t inode;
    std::int64_t offset;
    unsigned short size;
    unsigned char type;
    char name[1];
};

int find_main_image(struct dl_phdr_info *info, std::size_t, void *)
{
    if (info->dlpi_name != nullptr && info->dlpi_name[0] != '\0') {
        return 0;
    }
    g_program_headers = info->dlpi_phdr;
    g_program_header_count = info->dlpi_phnum;
    g_image_base = info->dlpi_addr;
    return 1;
}

unsigned char *resolve_relative(const ImageView &image, unsigned char *instruction,
                                unsigned int displacement_offset, unsigned int size)
{
    if (displacement_offset + sizeof(std::int32_t) > size ||
        !range_has_flags(image, instruction, size, PF_R | PF_X)) {
        return nullptr;
    }
    std::int32_t displacement = 0;
    std::memcpy(&displacement, instruction + displacement_offset, sizeof(displacement));
    const auto address = reinterpret_cast<std::intptr_t>(instruction) + size + displacement;
    auto *target = reinterpret_cast<unsigned char *>(address);
    return range_has_flags(image, target, 1, PF_R) ? target : nullptr;
}

unsigned char *resolve_call(const ImageView &image, unsigned char *instruction)
{
    if (!range_has_flags(image, instruction, 5, PF_R | PF_X) || instruction[0] != 0xE8) {
        return nullptr;
    }
    return resolve_relative(image, instruction, 1, 5);
}

bool acquire_lifecycle()
{
    unsigned int expected = 0;
    return __atomic_compare_exchange_n(&g_lifecycle_lock, &expected, 1, false, __ATOMIC_ACQUIRE,
                                       __ATOMIC_RELAXED);
}

void release_lifecycle()
{
    __atomic_store_n(&g_lifecycle_lock, 0, __ATOMIC_RELEASE);
}

bool single_threaded()
{
    const long directory = runtime::system_call(kOpenAt, kAtCurrentDirectory,
                                                reinterpret_cast<long>("/proc/self/task"),
                                                kOpenDirectory | kOpenCloseOnExec, 0);
    if (directory < 0) {
        return false;
    }
    unsigned int count = 0;
    char buffer[2048];
    while (true) {
        const long size = runtime::system_call(kGetDirectoryEntries, directory,
                                               reinterpret_cast<long>(buffer), sizeof(buffer));
        if (size <= 0) {
            break;
        }
        long offset = 0;
        while (offset < size) {
            const auto *entry = reinterpret_cast<const LinuxDirectoryEntry64 *>(buffer + offset);
            if (entry->size == 0 || offset + entry->size > size) {
                count = 2;
                break;
            }
            if (entry->name[0] != '.') {
                ++count;
            }
            offset += entry->size;
        }
        if (count > 1) {
            break;
        }
    }
    (void)runtime::system_call(kClose, directory);
    return count == 1;
}

} // namespace

void set_startup_context(char **environment) noexcept
{
    char **cursor = environment;
    while (*cursor != nullptr) {
        ++cursor;
    }
    auto *auxiliary = reinterpret_cast<Elf64_auxv_t *>(cursor + 1);
    std::uintptr_t program_headers = 0;
    unsigned long program_header_size = 0;
    while (auxiliary->a_type != AT_NULL) {
        if (auxiliary->a_type == AT_PHDR) {
            program_headers = auxiliary->a_un.a_val;
        }
        if (auxiliary->a_type == AT_PHNUM) {
            g_program_header_count = auxiliary->a_un.a_val;
        }
        if (auxiliary->a_type == AT_PHENT) {
            program_header_size = auxiliary->a_un.a_val;
        }
        ++auxiliary;
    }
    if (program_headers == 0 || g_program_header_count == 0 ||
        program_header_size != sizeof(Elf64_Phdr)) {
        g_program_header_count = 0;
        return;
    }
    g_program_headers = reinterpret_cast<const Elf64_Phdr *>(program_headers);
    g_image_base = 0;
    for (unsigned long index = 0; index < g_program_header_count; ++index) {
        if (g_program_headers[index].p_type == PT_PHDR) {
            g_image_base = program_headers - g_program_headers[index].p_vaddr;
            return;
        }
    }
    g_program_header_count = 0;
}

bool read_image_view(ImageView *image) noexcept
{
    image->count = 0;
    if (g_program_headers == nullptr || g_program_header_count == 0) {
        return false;
    }
    for (unsigned long index = 0; index < g_program_header_count; ++index) {
        const auto &header = g_program_headers[index];
        if (header.p_type != PT_LOAD || header.p_memsz == 0 || (header.p_flags & PF_R) == 0) {
            continue;
        }
        if (image->count == sizeof(image->segments) / sizeof(image->segments[0])) {
            image->count = 0;
            return false;
        }
        image->segments[image->count++] = {
            reinterpret_cast<unsigned char *>(g_image_base + header.p_vaddr), header.p_memsz,
            header.p_flags};
    }
    return image->count != 0;
}

void set_live_attach(bool enabled) noexcept
{
    g_live_attach = enabled;
    if (enabled && (g_program_headers == nullptr || g_program_header_count == 0)) {
        (void)dl_iterate_phdr(find_main_image, nullptr);
    }
}

bool range_has_flags(const ImageView &image, const void *address, std::size_t size,
                     unsigned int flags) noexcept
{
    const auto value = reinterpret_cast<std::uintptr_t>(address);
    for (unsigned int index = 0; index < image.count; ++index) {
        const auto &segment = image.segments[index];
        const auto begin = reinterpret_cast<std::uintptr_t>(segment.begin);
        if ((segment.flags & flags) == flags && value >= begin && value - begin < segment.size &&
            size <= segment.size - (value - begin)) {
            return true;
        }
    }
    return false;
}

phoenix_status find_access_gate(const ImageView &image, unsigned char **target) noexcept
{
    *target = nullptr;
    Pattern flow_pattern;
    Pattern read_pattern;
    Pattern stub_pattern;
    Pattern anchor_pattern;
    if (!parse_pattern(kAccessFlowSignature, &flow_pattern) ||
        !parse_pattern(kAccessReadSignature, &read_pattern) ||
        !parse_pattern(kAccessStubSignature, &stub_pattern) ||
        !parse_pattern(kAnchorReferenceSignature, &anchor_pattern)) {
        return PHOENIX_STATUS_PROFILE_MISMATCH;
    }
    unsigned char *flow = nullptr;
    for (unsigned int index = 0; index < image.count; ++index) {
        const auto &segment = image.segments[index];
        if ((segment.flags & (PF_R | PF_X)) == (PF_R | PF_X) &&
            !scan_pattern_range(segment.begin, segment.size, flow_pattern, &flow)) {
            return PHOENIX_STATUS_UNSUPPORTED_CLIENT;
        }
    }
    if (flow == nullptr) {
        return PHOENIX_STATUS_UNSUPPORTED_CLIENT;
    }
    auto *stub = resolve_call(image, flow + kFlowStubCallOffset);
    auto *read = resolve_call(image, flow + kFlowReadCallOffset);
    if (stub == nullptr || read == nullptr ||
        !range_has_flags(image, stub, stub_pattern.size, PF_R | PF_X) ||
        !range_has_flags(image, read, hooks::InlineHook::kEntryBytes, PF_R | PF_X) ||
        !pattern_matches(stub, stub_pattern) || !pattern_matches(read, read_pattern) ||
        resolve_call(image, stub + kStubReadCallOffset) != read) {
        return PHOENIX_STATUS_PROFILE_MISMATCH;
    }
    unsigned char *anchor_reference = nullptr;
    auto *search = flow + flow_pattern.size;
    if (!range_has_flags(image, search, kAnchorSearchBytes, PF_R | PF_X) ||
        !scan_pattern_range(search, kAnchorSearchBytes, anchor_pattern, &anchor_reference) ||
        anchor_reference == nullptr) {
        return PHOENIX_STATUS_PROFILE_MISMATCH;
    }
    auto *anchor = resolve_relative(image, anchor_reference, 3, 7);
    if (anchor == nullptr || !range_has_flags(image, anchor, sizeof(kAccessAnchor) - 1, PF_R) ||
        std::memcmp(anchor, kAccessAnchor, sizeof(kAccessAnchor) - 1) != 0) {
        return PHOENIX_STATUS_PROFILE_MISMATCH;
    }
    *target = read;
    return PHOENIX_STATUS_OK;
}

phoenix_status initialize() noexcept
{
    if (!acquire_lifecycle()) {
        return PHOENIX_STATUS_INITIALIZATION_IN_PROGRESS;
    }
    if (!g_initialized) {
        ImageView image;
        unsigned char *target = nullptr;
        g_result = read_image_view(&image) ? find_access_gate(image, &target)
                                           : PHOENIX_STATUS_UNSUPPORTED_CLIENT;
        if (g_result == PHOENIX_STATUS_OK) {
            if (!g_live_attach && !single_threaded()) {
                g_result = PHOENIX_STATUS_THREAD_QUIESCE_FAILED;
            } else if (!g_access_hook.prepare(target,
                                              reinterpret_cast<void *>(hooks::access_allowed))) {
                g_result = PHOENIX_STATUS_HOOK_FAILED;
            } else if (!g_live_attach && !single_threaded()) {
                (void)g_access_hook.remove();
                g_result = PHOENIX_STATUS_THREAD_QUIESCE_FAILED;
            } else if (!g_access_hook.enable()) {
                (void)g_access_hook.remove();
                g_result = PHOENIX_STATUS_HOOK_FAILED;
            }
        }
        g_initialized = true;
    }
    const phoenix_status result = g_result;
    release_lifecycle();
    return result;
}

void shutdown() noexcept
{
    if (!acquire_lifecycle()) {
        return;
    }
    if ((g_access_hook.target() == nullptr || single_threaded()) && g_access_hook.remove()) {
        g_initialized = false;
        g_result = PHOENIX_STATUS_INITIALIZATION_IN_PROGRESS;
    }
    release_lifecycle();
}

} // namespace phoenix::platform

#endif // defined(__linux__)
