#include "platform/windows/runtime.h"

#include <Windows.h>

#include <TlHelp32.h>

#include "platform/platform.h"

namespace phoenix::platform
{
namespace
{

constexpr unsigned int kMaxSuspendedThreads = 512;
constexpr unsigned int kMaximumSectionCount = 96;

struct ImageView {
    unsigned char *base;
    DWORD size;
    const IMAGE_SECTION_HEADER *sections;
    WORD section_count;
};

void *g_host_image;
volatile LONG g_initialize_state;
phoenix_status g_initialize_result = PHOENIX_STATUS_INITIALIZATION_IN_PROGRESS;
HANDLE g_suspended_threads[kMaxSuspendedThreads];
DWORD g_suspended_thread_ids[kMaxSuspendedThreads];
unsigned int g_suspended_thread_count;

bool image_range_is_valid(const ImageView &image, DWORD rva, ULONGLONG size)
{
    return rva < image.size && size <= static_cast<ULONGLONG>(image.size - rva);
}

bool read_image_view(void *host_image, ImageView *image)
{
    auto *base = static_cast<unsigned char *>(host_image);
    if (base == nullptr) {
        return false;
    }

    auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 ||
        static_cast<DWORD>(dos->e_lfanew) > 1024 * 1024) {
        return false;
    }

    auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
        nt->FileHeader.NumberOfSections == 0 ||
        nt->FileHeader.NumberOfSections > kMaximumSectionCount ||
        nt->FileHeader.SizeOfOptionalHeader < sizeof(IMAGE_OPTIONAL_HEADER64) ||
        nt->OptionalHeader.SizeOfImage == 0 ||
        nt->OptionalHeader.SizeOfHeaders > nt->OptionalHeader.SizeOfImage) {
        return false;
    }

    const ULONGLONG section_table_rva = static_cast<ULONGLONG>(dos->e_lfanew) + sizeof(DWORD) +
                                        sizeof(IMAGE_FILE_HEADER) +
                                        nt->FileHeader.SizeOfOptionalHeader;
    const ULONGLONG section_table_size =
        static_cast<ULONGLONG>(nt->FileHeader.NumberOfSections) * sizeof(IMAGE_SECTION_HEADER);
    if (section_table_rva > nt->OptionalHeader.SizeOfHeaders ||
        section_table_size > nt->OptionalHeader.SizeOfHeaders - section_table_rva) {
        return false;
    }

    image->base = base;
    image->size = nt->OptionalHeader.SizeOfImage;
    image->sections = reinterpret_cast<const IMAGE_SECTION_HEADER *>(base + section_table_rva);
    image->section_count = nt->FileHeader.NumberOfSections;
    return true;
}

bool find_unique_executable_pattern(const ImageView &image, const Pattern &pattern,
                                    unsigned char **match)
{
    *match = nullptr;
    for (WORD index = 0; index < image.section_count; ++index) {
        const IMAGE_SECTION_HEADER &section = image.sections[index];
        if ((section.Characteristics & IMAGE_SCN_MEM_EXECUTE) == 0 ||
            section.Misc.VirtualSize == 0) {
            continue;
        }
        if (!image_range_is_valid(image, section.VirtualAddress, section.Misc.VirtualSize) ||
            !scan_pattern_range(image.base + section.VirtualAddress, section.Misc.VirtualSize,
                                pattern, match)) {
            return false;
        }
    }
    return *match != nullptr;
}

bool pointer_range_is_valid(const ImageView &image, const unsigned char *pointer, unsigned int size)
{
    const ULONG_PTR address = reinterpret_cast<ULONG_PTR>(pointer);
    const ULONG_PTR base = reinterpret_cast<ULONG_PTR>(image.base);
    if (address < base || address - base > 0xFFFFFFFFULL) {
        return false;
    }
    return image_range_is_valid(image, static_cast<DWORD>(address - base), size);
}

bool pointer_range_is_executable(const ImageView &image, const unsigned char *pointer,
                                 unsigned int size)
{
    if (!pointer_range_is_valid(image, pointer, size)) {
        return false;
    }

    const DWORD rva = static_cast<DWORD>(pointer - image.base);
    for (WORD index = 0; index < image.section_count; ++index) {
        const IMAGE_SECTION_HEADER &section = image.sections[index];
        if ((section.Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0 &&
            rva >= section.VirtualAddress &&
            static_cast<ULONGLONG>(rva - section.VirtualAddress) + size <=
                section.Misc.VirtualSize) {
            return true;
        }
    }
    return false;
}

unsigned char *resolve_relative(const ImageView &image, unsigned char *instruction,
                                unsigned int displacement_offset, unsigned int instruction_size)
{
    if (!pointer_range_is_valid(image, instruction, instruction_size) ||
        displacement_offset + sizeof(DWORD) > instruction_size) {
        return nullptr;
    }

    const unsigned char *encoded = instruction + displacement_offset;
    const DWORD raw = static_cast<DWORD>(encoded[0]) | (static_cast<DWORD>(encoded[1]) << 8) |
                      (static_cast<DWORD>(encoded[2]) << 16) |
                      (static_cast<DWORD>(encoded[3]) << 24);
    LONGLONG displacement = raw;
    if ((raw & 0x80000000U) != 0) {
        displacement -= 0x100000000LL;
    }

    const LONGLONG instruction_rva = instruction - image.base;
    const LONGLONG target_rva = instruction_rva + instruction_size + displacement;
    if (target_rva < 0 || target_rva >= image.size) {
        return nullptr;
    }
    return image.base + target_rva;
}

unsigned char *resolve_call(const ImageView &image, unsigned char *instruction)
{
    if (!pointer_range_is_valid(image, instruction, 5) || instruction[0] != 0xE8) {
        return nullptr;
    }
    return resolve_relative(image, instruction, 1, 5);
}

bool string_equal(const char *actual, const char *expected, unsigned int size)
{
    for (unsigned int index = 0; index < size; ++index) {
        if (actual[index] != expected[index]) {
            return false;
        }
    }
    return true;
}

bool has_suspended_thread(DWORD thread_id)
{
    for (unsigned int index = 0; index < g_suspended_thread_count; ++index) {
        if (g_suspended_thread_ids[index] == thread_id) {
            return true;
        }
    }
    return false;
}

void resume_suspended_threads()
{
    while (g_suspended_thread_count != 0) {
        --g_suspended_thread_count;
        ResumeThread(g_suspended_threads[g_suspended_thread_count]);
        CloseHandle(g_suspended_threads[g_suspended_thread_count]);
        g_suspended_threads[g_suspended_thread_count] = nullptr;
    }
}

bool suspend_other_threads()
{
    const DWORD process_id = GetCurrentProcessId();
    const DWORD current_thread_id = GetCurrentThreadId();
    g_suspended_thread_count = 0;

    for (unsigned int pass = 0; pass < 4; ++pass) {
        bool added_thread = false;
        HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snapshot == INVALID_HANDLE_VALUE) {
            resume_suspended_threads();
            return false;
        }

        THREADENTRY32 entry;
        entry.dwSize = sizeof(entry);
        BOOL more = Thread32First(snapshot, &entry);
        while (more != FALSE) {
            if (entry.th32OwnerProcessID == process_id && entry.th32ThreadID != current_thread_id &&
                !has_suspended_thread(entry.th32ThreadID)) {
                if (g_suspended_thread_count == kMaxSuspendedThreads) {
                    CloseHandle(snapshot);
                    resume_suspended_threads();
                    return false;
                }

                HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT |
                                               THREAD_QUERY_INFORMATION,
                                           FALSE, entry.th32ThreadID);
                if (thread != nullptr) {
                    if (SuspendThread(thread) == static_cast<DWORD>(-1)) {
                        CloseHandle(thread);
                        CloseHandle(snapshot);
                        resume_suspended_threads();
                        return false;
                    }
                    const unsigned int index = g_suspended_thread_count++;
                    g_suspended_threads[index] = thread;
                    g_suspended_thread_ids[index] = entry.th32ThreadID;
                    added_thread = true;
                }
            }
            entry.dwSize = sizeof(entry);
            more = Thread32Next(snapshot, &entry);
        }
        CloseHandle(snapshot);

        if (!added_thread) {
            return true;
        }
    }

    resume_suspended_threads();
    return false;
}

bool suspended_instruction_pointers_are_safe(const unsigned char *patch_at, unsigned int patch_size)
{
    const DWORD64 begin = reinterpret_cast<DWORD64>(patch_at);
    const DWORD64 end = begin + patch_size;

    for (unsigned int index = 0; index < g_suspended_thread_count; ++index) {
        CONTEXT context;
        context.ContextFlags = CONTEXT_CONTROL;
        if (GetThreadContext(g_suspended_threads[index], &context) == FALSE ||
            (context.Rip >= begin && context.Rip < end)) {
            return false;
        }
    }
    return true;
}

phoenix_status patch_access_gate()
{
    ImageView image;
    if (!read_image_view(g_host_image, &image)) {
        return PHOENIX_STATUS_UNSUPPORTED_CLIENT;
    }

    Pattern flow_pattern;
    Pattern read_pattern;
    Pattern stub_pattern;
    Pattern anchor_reference_pattern;
    Pattern original_entry_pattern;
    Pattern allowed_entry_pattern;
    if (!parse_pattern(kAccessFlowSignature, &flow_pattern) ||
        !parse_pattern(kAccessReadSignature, &read_pattern) ||
        !parse_pattern(kAccessStubSignature, &stub_pattern) ||
        !parse_pattern(kAnchorReferenceSignature, &anchor_reference_pattern) ||
        !parse_pattern(kOriginalEntrySignature, &original_entry_pattern) ||
        !parse_pattern(kAllowedEntrySignature, &allowed_entry_pattern) ||
        !pattern_is_concrete(original_entry_pattern) ||
        !pattern_is_concrete(allowed_entry_pattern) || original_entry_pattern.size != 3 ||
        allowed_entry_pattern.size != original_entry_pattern.size) {
        return PHOENIX_STATUS_PROFILE_MISMATCH;
    }

    unsigned char *flow = nullptr;
    if (!find_unique_executable_pattern(image, flow_pattern, &flow)) {
        return PHOENIX_STATUS_UNSUPPORTED_CLIENT;
    }

    unsigned char *stub = resolve_call(image, flow + kFlowStubCallOffset);
    unsigned char *read = resolve_call(image, flow + kFlowReadCallOffset);
    if (stub == nullptr || read == nullptr ||
        !pointer_range_is_executable(image, stub, stub_pattern.size) ||
        !pointer_range_is_executable(image, read, read_pattern.size) ||
        !pattern_matches(stub, stub_pattern) || !pattern_matches(read, read_pattern) ||
        resolve_call(image, stub + kStubReadCallOffset) != read) {
        return PHOENIX_STATUS_PROFILE_MISMATCH;
    }

    unsigned char *anchor_reference = nullptr;
    unsigned char *anchor_search = flow + flow_pattern.size;
    if (!pointer_range_is_executable(image, anchor_search, kAnchorSearchBytes) ||
        !scan_pattern_range(anchor_search, kAnchorSearchBytes, anchor_reference_pattern,
                            &anchor_reference) ||
        anchor_reference == nullptr) {
        return PHOENIX_STATUS_PROFILE_MISMATCH;
    }

    unsigned char *anchor = resolve_relative(image, anchor_reference, 3, 7);
    if (anchor == nullptr || !pointer_range_is_valid(image, anchor, sizeof(kAccessAnchor)) ||
        !string_equal(reinterpret_cast<const char *>(anchor), kAccessAnchor,
                      sizeof(kAccessAnchor))) {
        return PHOENIX_STATUS_PROFILE_MISMATCH;
    }

    const bool original = pattern_matches(read, original_entry_pattern);
    const bool already_patched = pattern_matches(read, allowed_entry_pattern);
    if (!original && !already_patched) {
        return PHOENIX_STATUS_PROFILE_MISMATCH;
    }
    if (already_patched) {
        return PHOENIX_STATUS_OK;
    }

    if (!suspend_other_threads()) {
        return PHOENIX_STATUS_THREAD_QUIESCE_FAILED;
    }
    if (!suspended_instruction_pointers_are_safe(read, allowed_entry_pattern.size)) {
        resume_suspended_threads();
        return PHOENIX_STATUS_THREAD_QUIESCE_FAILED;
    }

    DWORD old_protection = 0;
    if (VirtualProtect(read, allowed_entry_pattern.size, PAGE_EXECUTE_READWRITE, &old_protection) ==
        FALSE) {
        resume_suspended_threads();
        return PHOENIX_STATUS_PATCH_FAILED;
    }

    volatile unsigned char *patch = read;
    for (unsigned int index = 0; index < allowed_entry_pattern.size; ++index) {
        patch[index] = allowed_entry_pattern.bytes[index];
    }
    const BOOL flushed =
        FlushInstructionCache(GetCurrentProcess(), read, allowed_entry_pattern.size);
    DWORD ignored_protection = 0;
    const BOOL restored =
        VirtualProtect(read, allowed_entry_pattern.size, old_protection, &ignored_protection);
    resume_suspended_threads();

    if (flushed == FALSE || restored == FALSE) {
        return PHOENIX_STATUS_PATCH_FAILED;
    }
    return PHOENIX_STATUS_OK;
}

} // namespace

void set_host_image(void *image) noexcept
{
    g_host_image = image;
}

phoenix_status initialize() noexcept
{
    const LONG state = InterlockedCompareExchange(&g_initialize_state, 1, 0);
    if (state == 1) {
        return PHOENIX_STATUS_INITIALIZATION_IN_PROGRESS;
    }
    if (state == 2) {
        return g_initialize_result;
    }

    g_initialize_result = patch_access_gate();
    InterlockedExchange(&g_initialize_state, 2);
    return g_initialize_result;
}

void shutdown() noexcept {}

} // namespace phoenix::platform
