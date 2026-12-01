#if defined(__linux__)

#include "runtime/syscalls.h"

#include <sys/syscall.h>
#include <unistd.h>

namespace phoenix::runtime
{

long system_call(long number, long first, long second, long third, long fourth, long fifth,
                 long sixth) noexcept
{
    register long fourth_register __asm__("r10") = fourth;
    register long fifth_register __asm__("r8") = fifth;
    register long sixth_register __asm__("r9") = sixth;
    long result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(first), "S"(second), "d"(third), "r"(fourth_register),
                       "r"(fifth_register), "r"(sixth_register)
                     : "rcx", "r11", "memory");
    return result;
}

unsigned long text_length(const char *text) noexcept
{
    unsigned long length = 0;
    while (text[length] != '\0') {
        ++length;
    }
    return length;
}

bool text_equal(const char *left, const char *right) noexcept
{
    unsigned long index = 0;
    while (left[index] == right[index]) {
        if (left[index] == '\0') {
            return true;
        }
        ++index;
    }
    return false;
}

bool text_starts_with(const char *text, const char *prefix) noexcept
{
    for (unsigned long index = 0; prefix[index] != '\0'; ++index) {
        if (text[index] != prefix[index]) {
            return false;
        }
    }
    return true;
}

const char *environment_value(char **environment, const char *name) noexcept
{
    const unsigned long size = text_length(name);
    for (unsigned int index = 0; environment[index] != nullptr; ++index) {
        const char *entry = environment[index];
        if (text_starts_with(entry, name) && entry[size] == '=') {
            return entry + size + 1;
        }
    }
    return nullptr;
}

void write_error(const char *text) noexcept
{
    (void)system_call(SYS_write, STDERR_FILENO, reinterpret_cast<long>(text), text_length(text));
}

} // namespace phoenix::runtime

#endif // defined(__linux__)
