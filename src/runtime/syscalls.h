#pragma once

namespace phoenix::runtime
{

#if defined(__linux__)
long system_call(long number, long first = 0, long second = 0, long third = 0, long fourth = 0,
                 long fifth = 0, long sixth = 0) noexcept;
#endif

unsigned long text_length(const char *text) noexcept;
bool text_equal(const char *left, const char *right) noexcept;
bool text_starts_with(const char *text, const char *prefix) noexcept;
const char *environment_value(char **environment, const char *name) noexcept;
void write_error(const char *text) noexcept;

} // namespace phoenix::runtime
