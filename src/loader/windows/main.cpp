#include <Windows.h>

#include <TlHelp32.h>
#include <phoenix/api.h>

namespace
{

constexpr unsigned int kPathCapacity = 1024;
constexpr DWORD kRemoteWaitMilliseconds = 15000;
constexpr DWORD kRemotePollMilliseconds = 10;
constexpr unsigned int kExportNameCapacity = 64;
constexpr DWORD kMaximumPeHeaderOffset = 1024 * 1024;
constexpr DWORD kMaximumExportCount = 4096;

enum class Mode {
    automatic,
    launch,
    attach,
};

enum class ParseResult {
    success,
    exit_success,
    error,
};

enum class ArgumentResult {
    value,
    end,
    error,
};

enum class ImageValidationResult {
    valid,
    open_failed,
    invalid_format,
    wrong_architecture,
    wrong_image_kind,
};

enum class RemoteInitializeResult {
    complete,
    abi_mismatch,
    error,
};

struct Config {
    Mode mode;
    wchar_t discord_path[kPathCapacity];
    wchar_t library_path[kPathCapacity];
};

Config g_config;
wchar_t g_token[kPathCapacity];
wchar_t g_scratch_path[kPathCapacity];
wchar_t g_command_line[kPathCapacity + 3];

unsigned int wide_length(const wchar_t *text)
{
    unsigned int length = 0;
    while (text[length] != L'\0') {
        ++length;
    }
    return length;
}

unsigned int narrow_length(const char *text)
{
    unsigned int length = 0;
    while (text[length] != '\0') {
        ++length;
    }
    return length;
}

bool copy_wide(wchar_t *destination, unsigned int capacity, const wchar_t *source)
{
    volatile wchar_t *output = destination;
    unsigned int index = 0;
    while (source[index] != L'\0') {
        if (index + 1 >= capacity) {
            return false;
        }
        output[index] = source[index];
        ++index;
    }
    output[index] = L'\0';
    return true;
}

bool append_wide(wchar_t *destination, unsigned int capacity, const wchar_t *suffix)
{
    volatile wchar_t *output = destination;
    const unsigned int start = wide_length(destination);
    unsigned int index = 0;
    while (suffix[index] != L'\0') {
        if (start + index + 1 >= capacity) {
            return false;
        }
        output[start + index] = suffix[index];
        ++index;
    }
    output[start + index] = L'\0';
    return true;
}

bool wide_equal(const wchar_t *left, const wchar_t *right)
{
    return CompareStringOrdinal(left, -1, right, -1, TRUE) == CSTR_EQUAL;
}

void write_text(const char *text)
{
    DWORD written = 0;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, narrow_length(text), &written, nullptr);
}

void write_error(const char *message, DWORD error)
{
    char digits[11];
    unsigned int count = 0;
    do {
        digits[count++] = static_cast<char>('0' + (error % 10));
        error /= 10;
    } while (error != 0 && count < sizeof(digits));

    write_text("error: ");
    write_text(message);
    write_text(" (Windows error ");
    while (count != 0) {
        --count;
        char character[2] = {digits[count], '\0'};
        write_text(character);
    }
    write_text(")\r\n");
}

ArgumentResult next_argument(const wchar_t *&cursor, wchar_t *argument, unsigned int capacity)
{
    while (*cursor == L' ' || *cursor == L'\t') {
        ++cursor;
    }
    if (*cursor == L'\0') {
        return ArgumentResult::end;
    }

    bool quoted = false;
    unsigned int length = 0;
    while (*cursor != L'\0') {
        if (!quoted && (*cursor == L' ' || *cursor == L'\t')) {
            break;
        }

        unsigned int slash_count = 0;
        while (*cursor == L'\\') {
            ++slash_count;
            ++cursor;
        }
        if (*cursor == L'"') {
            for (unsigned int index = 0; index < slash_count / 2; ++index) {
                if (length + 1 >= capacity) {
                    return ArgumentResult::error;
                }
                argument[length++] = L'\\';
            }

            if ((slash_count & 1U) != 0) {
                if (length + 1 >= capacity) {
                    return ArgumentResult::error;
                }
                argument[length++] = L'"';
            } else {
                quoted = !quoted;
            }
            ++cursor;
            continue;
        }

        while (slash_count != 0) {
            if (length + 1 >= capacity) {
                return ArgumentResult::error;
            }
            argument[length++] = L'\\';
            --slash_count;
        }
        if (*cursor == L'\0') {
            break;
        }
        if (length + 1 >= capacity) {
            return ArgumentResult::error;
        }
        argument[length++] = *cursor++;
    }
    if (quoted) {
        return ArgumentResult::error;
    }
    argument[length] = L'\0';
    return ArgumentResult::value;
}

bool normalize_path(wchar_t *path)
{
    const DWORD length = GetFullPathNameW(path, kPathCapacity, g_scratch_path, nullptr);
    if (length == 0 || length >= kPathCapacity) {
        return false;
    }
    return copy_wide(path, kPathCapacity, g_scratch_path);
}

bool default_discord_path(wchar_t *path)
{
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", path, kPathCapacity);
    return length != 0 && length < kPathCapacity &&
           append_wide(path, kPathCapacity, L"\\DiscordPhoenix\\app\\Discord.exe");
}

bool default_library_path(wchar_t *path)
{
    const DWORD length = GetModuleFileNameW(nullptr, path, kPathCapacity);
    if (length == 0 || length >= kPathCapacity) {
        return false;
    }

    unsigned int separator = length;
    while (separator != 0 && path[separator - 1] != L'\\' && path[separator - 1] != L'/') {
        --separator;
    }
    path[separator] = L'\0';
    return append_wide(path, kPathCapacity, L"phoenix.dll");
}

ParseResult parse_config()
{
    g_config.mode = Mode::automatic;
    if (!default_discord_path(g_config.discord_path) ||
        !default_library_path(g_config.library_path)) {
        write_text("error: could not determine the default Discord or Phoenix path\r\n");
        return ParseResult::error;
    }

    const wchar_t *cursor = GetCommandLineW();
    if (next_argument(cursor, g_token, kPathCapacity) != ArgumentResult::value) {
        write_text("error: could not parse the command line\r\n");
        return ParseResult::error;
    }

    bool mode_selected = false;
    ArgumentResult argument_result = ArgumentResult::end;
    while ((argument_result = next_argument(cursor, g_token, kPathCapacity)) ==
           ArgumentResult::value) {
        if (wide_equal(g_token, L"--auto")) {
            if (mode_selected) {
                write_text("error: choose only one of --auto, --launch, or --attach\r\n");
                return ParseResult::error;
            }
            g_config.mode = Mode::automatic;
            mode_selected = true;
        } else if (wide_equal(g_token, L"--launch")) {
            if (mode_selected) {
                write_text("error: choose only one of --auto, --launch, or --attach\r\n");
                return ParseResult::error;
            }
            g_config.mode = Mode::launch;
            mode_selected = true;
        } else if (wide_equal(g_token, L"--attach")) {
            if (mode_selected) {
                write_text("error: choose only one of --auto, --launch, or --attach\r\n");
                return ParseResult::error;
            }
            g_config.mode = Mode::attach;
            mode_selected = true;
        } else if (wide_equal(g_token, L"--discord")) {
            if (next_argument(cursor, g_token, kPathCapacity) != ArgumentResult::value ||
                g_token[0] == L'\0' || !copy_wide(g_config.discord_path, kPathCapacity, g_token)) {
                write_text("error: --discord requires a path\r\n");
                return ParseResult::error;
            }
        } else if (wide_equal(g_token, L"--library")) {
            if (next_argument(cursor, g_token, kPathCapacity) != ArgumentResult::value ||
                g_token[0] == L'\0' || !copy_wide(g_config.library_path, kPathCapacity, g_token)) {
                write_text("error: --library requires a path\r\n");
                return ParseResult::error;
            }
        } else if (wide_equal(g_token, L"--help") || wide_equal(g_token, L"-h")) {
            write_text("phoenix-loader [--auto|--launch|--attach] [--discord PATH] "
                       "[--library PATH]\r\n");
            return ParseResult::exit_success;
        } else {
            write_text("error: unknown command-line option; use --help for usage\r\n");
            return ParseResult::error;
        }
    }
    if (argument_result == ArgumentResult::error) {
        write_text("error: malformed or overlong command-line argument\r\n");
        return ParseResult::error;
    }

    if (!normalize_path(g_config.discord_path) || !normalize_path(g_config.library_path)) {
        write_text("error: a configured path is invalid or too long\r\n");
        return ParseResult::error;
    }
    return ParseResult::success;
}

bool regular_file_exists(const wchar_t *path)
{
    const DWORD attributes = GetFileAttributesW(path);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool file_range_is_valid(ULONGLONG offset, ULONGLONG size, ULONGLONG file_size)
{
    return offset <= file_size && size <= file_size - offset;
}

bool read_file_at(HANDLE file, ULONGLONG offset, void *destination, DWORD size)
{
    LARGE_INTEGER position;
    position.QuadPart = static_cast<LONGLONG>(offset);
    if (SetFilePointerEx(file, position, nullptr, FILE_BEGIN) == FALSE) {
        return false;
    }

    DWORD bytes_read = 0;
    return ReadFile(file, destination, size, &bytes_read, nullptr) != FALSE && bytes_read == size;
}

ImageValidationResult validate_image(const wchar_t *path, bool expect_library, DWORD *open_error)
{
    HANDLE file =
        CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        *open_error = GetLastError();
        return ImageValidationResult::open_failed;
    }

    LARGE_INTEGER raw_file_size;
    IMAGE_DOS_HEADER dos;
    const bool read_dos = GetFileSizeEx(file, &raw_file_size) != FALSE &&
                          raw_file_size.QuadPart >= 0 && read_file_at(file, 0, &dos, sizeof(dos));
    if (!read_dos || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 ||
        static_cast<DWORD>(dos.e_lfanew) > kMaximumPeHeaderOffset) {
        CloseHandle(file);
        return ImageValidationResult::invalid_format;
    }

    const ULONGLONG file_size = static_cast<ULONGLONG>(raw_file_size.QuadPart);
    const ULONGLONG nt_offset = static_cast<DWORD>(dos.e_lfanew);
    IMAGE_NT_HEADERS64 nt;
    if (!file_range_is_valid(nt_offset, sizeof(nt), file_size) ||
        !read_file_at(file, nt_offset, &nt, sizeof(nt)) || nt.Signature != IMAGE_NT_SIGNATURE) {
        CloseHandle(file);
        return ImageValidationResult::invalid_format;
    }
    if (nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64) {
        CloseHandle(file);
        return ImageValidationResult::wrong_architecture;
    }
    if (nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
        nt.FileHeader.SizeOfOptionalHeader < sizeof(IMAGE_OPTIONAL_HEADER64) ||
        (nt.FileHeader.Characteristics & IMAGE_FILE_EXECUTABLE_IMAGE) == 0) {
        CloseHandle(file);
        return ImageValidationResult::invalid_format;
    }
    CloseHandle(file);

    const bool is_library = (nt.FileHeader.Characteristics & IMAGE_FILE_DLL) != 0;
    if (is_library != expect_library) {
        return ImageValidationResult::wrong_image_kind;
    }
    return ImageValidationResult::valid;
}

bool validate_configured_images()
{
    DWORD error = ERROR_SUCCESS;
    ImageValidationResult result = validate_image(g_config.discord_path, false, &error);
    if (result == ImageValidationResult::open_failed) {
        write_error("could not inspect Discord.exe", error);
        return false;
    }
    if (result == ImageValidationResult::invalid_format ||
        result == ImageValidationResult::wrong_image_kind) {
        write_text("error: the configured Discord.exe is not a valid Windows executable.\r\n");
        return false;
    }
    if (result == ImageValidationResult::wrong_architecture) {
        write_text("error: the configured Discord.exe is not an x64 executable.\r\n");
        return false;
    }

    result = validate_image(g_config.library_path, true, &error);
    if (result == ImageValidationResult::open_failed) {
        write_error("could not inspect phoenix.dll", error);
        return false;
    }
    if (result == ImageValidationResult::invalid_format ||
        result == ImageValidationResult::wrong_image_kind) {
        write_text("error: the configured phoenix.dll is not a valid Windows DLL.\r\n");
        return false;
    }
    if (result == ImageValidationResult::wrong_architecture) {
        write_text("error: the configured phoenix.dll is not an x64 DLL.\r\n");
        return false;
    }
    return true;
}

bool find_process(const wchar_t *expected_path, DWORD *process_id)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return false;
    }

    PROCESSENTRY32W entry;
    entry.dwSize = sizeof(entry);
    BOOL more = Process32FirstW(snapshot, &entry);
    while (more != FALSE) {
        if (wide_equal(entry.szExeFile, L"Discord.exe")) {
            HANDLE process =
                OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
            if (process != nullptr) {
                wchar_t image_path[kPathCapacity];
                DWORD capacity = kPathCapacity;
                const BOOL queried = QueryFullProcessImageNameW(process, 0, image_path, &capacity);
                CloseHandle(process);
                if (queried != FALSE && wide_equal(image_path, expected_path)) {
                    *process_id = entry.th32ProcessID;
                    CloseHandle(snapshot);
                    return true;
                }
            }
        }
        entry.dwSize = sizeof(entry);
        more = Process32NextW(snapshot, &entry);
    }

    CloseHandle(snapshot);
    return false;
}

bool find_module(DWORD process_id, const wchar_t *expected_path, unsigned char **base)
{
    HANDLE snapshot = INVALID_HANDLE_VALUE;
    for (unsigned int attempt = 0; attempt < 8; ++attempt) {
        snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, process_id);
        if (snapshot != INVALID_HANDLE_VALUE || GetLastError() != ERROR_BAD_LENGTH) {
            break;
        }
    }
    if (snapshot == INVALID_HANDLE_VALUE) {
        return false;
    }

    MODULEENTRY32W entry;
    entry.dwSize = sizeof(entry);
    BOOL more = Module32FirstW(snapshot, &entry);
    while (more != FALSE) {
        if (wide_equal(entry.szExePath, expected_path)) {
            *base = entry.modBaseAddr;
            CloseHandle(snapshot);
            return true;
        }
        entry.dwSize = sizeof(entry);
        more = Module32NextW(snapshot, &entry);
    }

    CloseHandle(snapshot);
    return false;
}

const wchar_t *base_name(const wchar_t *path)
{
    const wchar_t *name = path;
    for (const wchar_t *cursor = path; *cursor != L'\0'; ++cursor) {
        if (*cursor == L'\\' || *cursor == L'/') {
            name = cursor + 1;
        }
    }
    return name;
}

bool find_module_by_name(DWORD process_id, const wchar_t *expected_name, unsigned char **base)
{
    HANDLE snapshot = INVALID_HANDLE_VALUE;
    for (unsigned int attempt = 0; attempt < 8; ++attempt) {
        snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, process_id);
        if (snapshot != INVALID_HANDLE_VALUE || GetLastError() != ERROR_BAD_LENGTH) {
            break;
        }
    }
    if (snapshot == INVALID_HANDLE_VALUE) {
        return false;
    }

    MODULEENTRY32W entry;
    entry.dwSize = sizeof(entry);
    BOOL more = Module32FirstW(snapshot, &entry);
    while (more != FALSE) {
        if (wide_equal(entry.szModule, expected_name)) {
            *base = entry.modBaseAddr;
            CloseHandle(snapshot);
            return true;
        }
        entry.dwSize = sizeof(entry);
        more = Module32NextW(snapshot, &entry);
    }

    CloseHandle(snapshot);
    return false;
}

bool process_is_amd64(HANDLE process)
{
    USHORT process_machine = IMAGE_FILE_MACHINE_UNKNOWN;
    USHORT native_machine = IMAGE_FILE_MACHINE_UNKNOWN;
    if (IsWow64Process2(process, &process_machine, &native_machine) == FALSE) {
        return false;
    }

    const USHORT effective_machine =
        process_machine == IMAGE_FILE_MACHINE_UNKNOWN ? native_machine : process_machine;
    if (effective_machine != IMAGE_FILE_MACHINE_AMD64) {
        SetLastError(ERROR_BAD_EXE_FORMAT);
        return false;
    }
    return true;
}

LPTHREAD_START_ROUTINE remote_system_procedure(DWORD process_id, const wchar_t *module_name,
                                               const char *procedure_name,
                                               bool allow_startup_mapping)
{
    HMODULE module = GetModuleHandleW(module_name);
    if (module == nullptr) {
        return nullptr;
    }
    FARPROC procedure = GetProcAddress(module, procedure_name);
    if (procedure == nullptr) {
        return nullptr;
    }

    HMODULE owner = nullptr;
    const auto procedure_address = reinterpret_cast<ULONG_PTR>(procedure);
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(procedure_address), &owner) == FALSE) {
        return nullptr;
    }

    wchar_t owner_path[kPathCapacity];
    const DWORD owner_path_length = GetModuleFileNameW(owner, owner_path, kPathCapacity);
    if (owner_path_length == 0 || owner_path_length >= kPathCapacity) {
        return nullptr;
    }

    unsigned char *remote_owner = nullptr;
    if (!find_module_by_name(process_id, base_name(owner_path), &remote_owner)) {
        // A newly created suspended process has not necessarily published KernelBase in its
        // module list yet. System image mappings use the same boot-wide randomized address, so
        // the queued startup APC can use this process's address until the target publishes it.
        if (allow_startup_mapping) {
            return reinterpret_cast<LPTHREAD_START_ROUTINE>(procedure_address);
        }
        SetLastError(ERROR_MOD_NOT_FOUND);
        return nullptr;
    }

    const ULONG_PTR procedure_rva = procedure_address - reinterpret_cast<ULONG_PTR>(owner);
    return reinterpret_cast<LPTHREAD_START_ROUTINE>(remote_owner + procedure_rva);
}

bool write_remote_path(HANDLE process, const wchar_t *path, void **remote_path)
{
    const SIZE_T size = static_cast<SIZE_T>(wide_length(path) + 1) * sizeof(wchar_t);
    void *remote = VirtualAllocEx(process, nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (remote == nullptr) {
        return false;
    }
    if (WriteProcessMemory(process, remote, path, size, nullptr) == FALSE) {
        const DWORD error = GetLastError();
        VirtualFreeEx(process, remote, 0, MEM_RELEASE);
        SetLastError(error);
        return false;
    }
    *remote_path = remote;
    return true;
}

bool inject_library(HANDLE process, DWORD process_id, unsigned char **remote_base)
{
    unsigned char *conflicting_base = nullptr;
    if (find_module_by_name(process_id, base_name(g_config.library_path), &conflicting_base)) {
        SetLastError(ERROR_ALREADY_EXISTS);
        return false;
    }

    LPTHREAD_START_ROUTINE load_library =
        remote_system_procedure(process_id, L"kernel32.dll", "LoadLibraryW", false);
    void *remote_path = nullptr;
    if (load_library == nullptr ||
        !write_remote_path(process, g_config.library_path, &remote_path)) {
        return false;
    }

    HANDLE thread = CreateRemoteThread(process, nullptr, 0, load_library, remote_path, 0, nullptr);
    if (thread == nullptr) {
        const DWORD error = GetLastError();
        VirtualFreeEx(process, remote_path, 0, MEM_RELEASE);
        SetLastError(error);
        return false;
    }

    const DWORD wait = WaitForSingleObject(thread, kRemoteWaitMilliseconds);
    DWORD error = ERROR_SUCCESS;
    if (wait == WAIT_TIMEOUT) {
        error = ERROR_TIMEOUT;
    } else if (wait != WAIT_OBJECT_0) {
        error = GetLastError();
    }
    CloseHandle(thread);
    if (wait != WAIT_OBJECT_0) {
        SetLastError(error);
        return false;
    }

    VirtualFreeEx(process, remote_path, 0, MEM_RELEASE);
    if (!find_module(process_id, g_config.library_path, remote_base)) {
        SetLastError(ERROR_MOD_NOT_FOUND);
        return false;
    }
    return true;
}

bool image_range_is_valid(DWORD rva, ULONGLONG size, DWORD image_size)
{
    return rva < image_size && size <= static_cast<ULONGLONG>(image_size - rva);
}

bool read_remote(HANDLE process, const void *source, void *destination, SIZE_T size)
{
    SIZE_T bytes_read = 0;
    return ReadProcessMemory(process, source, destination, size, &bytes_read) != FALSE &&
           bytes_read == size;
}

bool remote_string_equal(HANDLE process, const unsigned char *remote, DWORD rva, DWORD image_size,
                         const char *expected)
{
    const unsigned int length = narrow_length(expected);
    if (length + 1 > kExportNameCapacity ||
        !image_range_is_valid(rva, static_cast<ULONGLONG>(length) + 1, image_size)) {
        return false;
    }

    char actual[kExportNameCapacity];
    if (!read_remote(process, remote + rva, actual, length + 1)) {
        return false;
    }
    for (unsigned int index = 0; index <= length; ++index) {
        if (actual[index] != expected[index]) {
            return false;
        }
    }
    return true;
}

bool find_remote_export(HANDLE process, unsigned char *remote_base, const char *name,
                        unsigned char **address)
{
    IMAGE_DOS_HEADER dos;
    if (!read_remote(process, remote_base, &dos, sizeof(dos)) ||
        dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 ||
        static_cast<DWORD>(dos.e_lfanew) > kMaximumPeHeaderOffset) {
        SetLastError(ERROR_BAD_EXE_FORMAT);
        return false;
    }

    IMAGE_NT_HEADERS64 nt;
    if (!read_remote(process, remote_base + dos.e_lfanew, &nt, sizeof(nt)) ||
        nt.Signature != IMAGE_NT_SIGNATURE || nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 ||
        nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
        nt.FileHeader.SizeOfOptionalHeader < sizeof(IMAGE_OPTIONAL_HEADER64) ||
        nt.OptionalHeader.SizeOfImage == 0 ||
        nt.OptionalHeader.SizeOfHeaders > nt.OptionalHeader.SizeOfImage ||
        static_cast<ULONGLONG>(dos.e_lfanew) + sizeof(nt) > nt.OptionalHeader.SizeOfHeaders) {
        SetLastError(ERROR_BAD_EXE_FORMAT);
        return false;
    }

    const DWORD image_size = nt.OptionalHeader.SizeOfImage;
    const IMAGE_DATA_DIRECTORY exports =
        nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (exports.VirtualAddress == 0 ||
        !image_range_is_valid(exports.VirtualAddress, exports.Size, image_size) ||
        exports.Size < sizeof(IMAGE_EXPORT_DIRECTORY)) {
        SetLastError(ERROR_PROC_NOT_FOUND);
        return false;
    }

    IMAGE_EXPORT_DIRECTORY directory;
    if (!read_remote(process, remote_base + exports.VirtualAddress, &directory,
                     sizeof(directory)) ||
        directory.NumberOfNames == 0 || directory.NumberOfFunctions == 0 ||
        directory.NumberOfNames > kMaximumExportCount ||
        directory.NumberOfFunctions > kMaximumExportCount || directory.AddressOfNames == 0 ||
        directory.AddressOfNameOrdinals == 0 || directory.AddressOfFunctions == 0 ||
        !image_range_is_valid(directory.AddressOfNames,
                              static_cast<ULONGLONG>(directory.NumberOfNames) * sizeof(DWORD),
                              image_size) ||
        !image_range_is_valid(directory.AddressOfNameOrdinals,
                              static_cast<ULONGLONG>(directory.NumberOfNames) * sizeof(WORD),
                              image_size) ||
        !image_range_is_valid(directory.AddressOfFunctions,
                              static_cast<ULONGLONG>(directory.NumberOfFunctions) * sizeof(DWORD),
                              image_size)) {
        SetLastError(ERROR_BAD_EXE_FORMAT);
        return false;
    }

    for (DWORD index = 0; index < directory.NumberOfNames; ++index) {
        DWORD name_rva = 0;
        if (!read_remote(process, remote_base + directory.AddressOfNames + index * sizeof(DWORD),
                         &name_rva, sizeof(name_rva))) {
            return false;
        }
        if (!remote_string_equal(process, remote_base, name_rva, image_size, name)) {
            continue;
        }

        WORD ordinal = 0;
        if (!read_remote(process,
                         remote_base + directory.AddressOfNameOrdinals + index * sizeof(WORD),
                         &ordinal, sizeof(ordinal)) ||
            ordinal >= directory.NumberOfFunctions) {
            SetLastError(ERROR_BAD_EXE_FORMAT);
            return false;
        }

        DWORD function_rva = 0;
        if (!read_remote(process,
                         remote_base + directory.AddressOfFunctions + ordinal * sizeof(DWORD),
                         &function_rva, sizeof(function_rva)) ||
            !image_range_is_valid(function_rva, 1, image_size) ||
            (function_rva >= exports.VirtualAddress &&
             static_cast<ULONGLONG>(function_rva - exports.VirtualAddress) < exports.Size)) {
            SetLastError(ERROR_BAD_EXE_FORMAT);
            return false;
        }
        *address = remote_base + function_rva;
        return true;
    }

    SetLastError(ERROR_PROC_NOT_FOUND);
    return false;
}

bool call_remote(HANDLE process, unsigned char *procedure, DWORD *result)
{
    auto start = reinterpret_cast<LPTHREAD_START_ROUTINE>(procedure);
    HANDLE thread = CreateRemoteThread(process, nullptr, 0, start, nullptr, 0, nullptr);
    if (thread == nullptr) {
        return false;
    }

    const DWORD wait = WaitForSingleObject(thread, kRemoteWaitMilliseconds);
    DWORD error = ERROR_SUCCESS;
    if (wait == WAIT_TIMEOUT) {
        error = ERROR_TIMEOUT;
    } else if (wait != WAIT_OBJECT_0 || GetExitCodeThread(thread, result) == FALSE) {
        error = GetLastError();
    }
    CloseHandle(thread);
    if (error != ERROR_SUCCESS) {
        SetLastError(error);
        return false;
    }
    return true;
}

bool call_remote_export(HANDLE process, unsigned char *remote_base, const char *name, DWORD *result)
{
    unsigned char *procedure = nullptr;
    return find_remote_export(process, remote_base, name, &procedure) &&
           call_remote(process, procedure, result);
}

RemoteInitializeResult initialize_remote(HANDLE process, unsigned char *remote_base,
                                         phoenix_status *status)
{
    DWORD abi_version = 0;
    if (!call_remote_export(process, remote_base, "phoenix_get_abi_version", &abi_version)) {
        return RemoteInitializeResult::error;
    }
    if (abi_version != PHOENIX_ABI_VERSION) {
        return RemoteInitializeResult::abi_mismatch;
    }

    const unsigned int attempts = kRemoteWaitMilliseconds / kRemotePollMilliseconds;
    for (unsigned int attempt = 0; attempt < attempts; ++attempt) {
        DWORD raw_status = PHOENIX_STATUS_INITIALIZATION_IN_PROGRESS;
        if (!call_remote_export(process, remote_base, "phoenix_initialize", &raw_status)) {
            return RemoteInitializeResult::error;
        }
        *status = static_cast<phoenix_status>(raw_status);
        if (*status != PHOENIX_STATUS_INITIALIZATION_IN_PROGRESS) {
            return RemoteInitializeResult::complete;
        }

        const DWORD process_wait = WaitForSingleObject(process, 0);
        if (process_wait == WAIT_OBJECT_0) {
            SetLastError(ERROR_PROCESS_ABORTED);
            return RemoteInitializeResult::error;
        }
        if (process_wait == WAIT_FAILED) {
            return RemoteInitializeResult::error;
        }
        Sleep(kRemotePollMilliseconds);
    }

    SetLastError(ERROR_TIMEOUT);
    return RemoteInitializeResult::error;
}

bool wait_for_module(HANDLE process, DWORD process_id, const wchar_t *path,
                     unsigned char **remote_base)
{
    const unsigned int attempts = kRemoteWaitMilliseconds / kRemotePollMilliseconds;
    for (unsigned int attempt = 0; attempt < attempts; ++attempt) {
        if (find_module(process_id, path, remote_base)) {
            return true;
        }

        const DWORD process_wait = WaitForSingleObject(process, 0);
        if (process_wait == WAIT_OBJECT_0) {
            SetLastError(ERROR_PROCESS_ABORTED);
            return false;
        }
        if (process_wait == WAIT_FAILED) {
            return false;
        }
        Sleep(kRemotePollMilliseconds);
    }

    SetLastError(ERROR_TIMEOUT);
    return false;
}

int initialize_and_report(HANDLE process, unsigned char *remote_base, bool live_attach)
{
    phoenix_status status = PHOENIX_STATUS_INITIALIZATION_IN_PROGRESS;
    const RemoteInitializeResult result = initialize_remote(process, remote_base, &status);
    if (result == RemoteInitializeResult::abi_mismatch) {
        write_text("error: phoenix.dll uses an incompatible loader ABI.\r\n");
        return 3;
    }
    if (result == RemoteInitializeResult::error) {
        write_error("could not initialize phoenix.dll", GetLastError());
        return 3;
    }

    switch (status) {
    case PHOENIX_STATUS_OK:
        if (live_attach) {
            write_text("Pisscord loaded.\r\n");
        } else {
            write_text("Pisscord started successfully.\r\n");
        }
        return 0;
    case PHOENIX_STATUS_UNSUPPORTED_PLATFORM:
        write_text("error: phoenix.dll does not support this platform.\r\n");
        return 4;
    case PHOENIX_STATUS_UNSUPPORTED_CLIENT:
        write_text("error: this Discord Phoenix build is not supported.\r\n");
        return 4;
    case PHOENIX_STATUS_PROFILE_MISMATCH:
        write_text("error: the client code did not match.\r\n");
        return 5;
    case PHOENIX_STATUS_THREAD_QUIESCE_FAILED:
        write_text("error: the client could not be paused safely.\r\n");
        return 6;
    case PHOENIX_STATUS_PATCH_FAILED:
        write_text("error: Windows rejected the patch.\r\n");
        return 7;
    default:
        write_text("error: phoenix.dll returned an unknown initialization status.\r\n");
        return 8;
    }
}

int attach(DWORD process_id)
{
    constexpr DWORD access = PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                             PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ |
                             SYNCHRONIZE;
    HANDLE process = OpenProcess(access, FALSE, process_id);
    if (process == nullptr) {
        write_error("could not open Discord Phoenix", GetLastError());
        return 2;
    }
    if (!process_is_amd64(process)) {
        write_error("Discord Phoenix is not a compatible x64 process", GetLastError());
        CloseHandle(process);
        return 2;
    }

    unsigned char *remote_base = nullptr;
    if (!find_module(process_id, g_config.library_path, &remote_base)) {
        if (!inject_library(process, process_id, &remote_base)) {
            const DWORD error = GetLastError();
            if (error == ERROR_ALREADY_EXISTS) {
                write_text("error: a different phoenix.dll is already loaded in Discord "
                           "Phoenix.\r\n");
            } else {
                write_error("LoadLibraryW injection failed", error);
            }
            CloseHandle(process);
            return 3;
        }
    }

    const int result = initialize_and_report(process, remote_base, true);
    CloseHandle(process);
    return result;
}

bool build_launch_command_line()
{
    volatile wchar_t *command_line = g_command_line;
    const unsigned int path_length = wide_length(g_config.discord_path);
    if (path_length + 3 > sizeof(g_command_line) / sizeof(g_command_line[0])) {
        return false;
    }
    command_line[0] = L'"';
    for (unsigned int index = 0; index < path_length; ++index) {
        command_line[index + 1] = g_config.discord_path[index];
    }
    command_line[path_length + 1] = L'"';
    command_line[path_length + 2] = L'\0';
    return true;
}

bool parent_directory(const wchar_t *path, wchar_t *directory)
{
    if (!copy_wide(directory, kPathCapacity, path)) {
        return false;
    }
    unsigned int length = wide_length(directory);
    while (length != 0 && directory[length - 1] != L'\\' && directory[length - 1] != L'/') {
        --length;
    }
    if (length == 0) {
        return false;
    }
    if (length == 3 && directory[1] == L':') {
        directory[length] = L'\0';
    } else {
        directory[length - 1] = L'\0';
    }
    return true;
}

void stop_launched_process(HANDLE process, UINT exit_code)
{
    if (TerminateProcess(process, exit_code) != FALSE) {
        (void)WaitForSingleObject(process, kRemoteWaitMilliseconds);
    }
}

int launch()
{
    STARTUPINFOW startup;
    PROCESS_INFORMATION process_info;
    for (unsigned int index = 0; index < sizeof(startup); ++index) {
        reinterpret_cast<volatile unsigned char *>(&startup)[index] = 0;
    }
    for (unsigned int index = 0; index < sizeof(process_info); ++index) {
        reinterpret_cast<volatile unsigned char *>(&process_info)[index] = 0;
    }
    startup.cb = sizeof(startup);

    wchar_t directory[kPathCapacity];
    if (!build_launch_command_line() || !parent_directory(g_config.discord_path, directory)) {
        write_text("error: the Discord Phoenix path is too long\r\n");
        return 2;
    }

    if (CreateProcessW(g_config.discord_path, g_command_line, nullptr, nullptr, FALSE,
                       CREATE_SUSPENDED, nullptr, directory, &startup, &process_info) == FALSE) {
        write_error("could not launch Discord Phoenix", GetLastError());
        return 2;
    }
    if (!process_is_amd64(process_info.hProcess)) {
        const DWORD error = GetLastError();
        stop_launched_process(process_info.hProcess, 1);
        CloseHandle(process_info.hThread);
        CloseHandle(process_info.hProcess);
        write_error("Discord Phoenix did not start as a compatible x64 process", error);
        return 2;
    }

    void *remote_path = nullptr;
    LPTHREAD_START_ROUTINE load_library =
        remote_system_procedure(process_info.dwProcessId, L"kernel32.dll", "LoadLibraryW", true);
    const PAPCFUNC load_library_apc =
        reinterpret_cast<PAPCFUNC>(reinterpret_cast<ULONG_PTR>(load_library));
    const bool prepared =
        load_library != nullptr &&
        write_remote_path(process_info.hProcess, g_config.library_path, &remote_path) &&
        QueueUserAPC(load_library_apc, process_info.hThread,
                     reinterpret_cast<ULONG_PTR>(remote_path)) != 0;
    if (!prepared) {
        const DWORD error = GetLastError();
        if (remote_path != nullptr) {
            VirtualFreeEx(process_info.hProcess, remote_path, 0, MEM_RELEASE);
        }
        stop_launched_process(process_info.hProcess, 1);
        CloseHandle(process_info.hThread);
        CloseHandle(process_info.hProcess);
        write_error("could not queue LoadLibraryW", error);
        return 3;
    }

    if (ResumeThread(process_info.hThread) == static_cast<DWORD>(-1)) {
        const DWORD error = GetLastError();
        stop_launched_process(process_info.hProcess, 1);
        CloseHandle(process_info.hThread);
        CloseHandle(process_info.hProcess);
        write_error("could not resume Discord Phoenix", error);
        return 3;
    }
    CloseHandle(process_info.hThread);

    unsigned char *library_base = nullptr;
    if (!wait_for_module(process_info.hProcess, process_info.dwProcessId, g_config.library_path,
                         &library_base)) {
        const DWORD error = GetLastError();
        stop_launched_process(process_info.hProcess, 3);
        write_error("phoenix.dll did not load", error);
        CloseHandle(process_info.hProcess);
        return 3;
    }

    VirtualFreeEx(process_info.hProcess, remote_path, 0, MEM_RELEASE);
    const int result = initialize_and_report(process_info.hProcess, library_base, false);
    if (result != 0) {
        stop_launched_process(process_info.hProcess, static_cast<UINT>(result));
    }
    CloseHandle(process_info.hProcess);
    return result;
}

int run()
{
    const ParseResult parse_result = parse_config();
    if (parse_result == ParseResult::exit_success) {
        return 0;
    }
    if (parse_result == ParseResult::error) {
        return 1;
    }
    if (!regular_file_exists(g_config.discord_path)) {
        write_text("error: Discord.exe was not found; use --discord <PATH>.\r\n");
        return 1;
    }
    if (!regular_file_exists(g_config.library_path)) {
        write_text("error: phoenix.dll was not found; place it beside the loader or use "
                   "--library <PATH>.\r\n");
        return 1;
    }
    if (!validate_configured_images()) {
        return 1;
    }

    DWORD process_id = 0;
    const bool running = find_process(g_config.discord_path, &process_id);
    if (g_config.mode == Mode::launch) {
        if (running) {
            write_text("error: Discord Phoenix is already running; use --attach or --auto.\r\n");
            return 2;
        }
        return launch();
    }
    if (g_config.mode == Mode::attach) {
        if (!running) {
            write_text("error: Discord Phoenix is not running; use --launch or --auto.\r\n");
            return 2;
        }
        return attach(process_id);
    }
    return running ? attach(process_id) : launch();
}

} // namespace

extern "C" void loader_entry()
{
    ExitProcess(static_cast<UINT>(run()));
}
