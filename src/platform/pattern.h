#pragma once

namespace phoenix::platform
{

constexpr unsigned int kMaxPatternBytes = 64;

struct Pattern {
    unsigned char bytes[kMaxPatternBytes];
    unsigned char required[kMaxPatternBytes];
    unsigned int size;
};

inline bool pattern_space(char character)
{
    return character == ' ' || character == '\t' || character == '\r' || character == '\n';
}

inline int hex_value(char character)
{
    if (character >= '0' && character <= '9') {
        return character - '0';
    }
    if (character >= 'A' && character <= 'F') {
        return character - 'A' + 10;
    }
    if (character >= 'a' && character <= 'f') {
        return character - 'a' + 10;
    }
    return -1;
}

inline bool parse_pattern(const char *text, Pattern *pattern)
{
    pattern->size = 0;
    while (true) {
        while (pattern_space(*text)) {
            ++text;
        }
        if (*text == '\0') {
            return pattern->size != 0;
        }
        if (pattern->size == kMaxPatternBytes) {
            return false;
        }

        const unsigned int index = pattern->size++;
        if (text[0] == '?' && text[1] == '?') {
            pattern->bytes[index] = 0;
            pattern->required[index] = 0;
        } else {
            const int high = hex_value(text[0]);
            const int low = hex_value(text[1]);
            if (high < 0 || low < 0) {
                return false;
            }
            pattern->bytes[index] = static_cast<unsigned char>((high << 4) | low);
            pattern->required[index] = 1;
        }
        text += 2;
        if (*text != '\0' && !pattern_space(*text)) {
            return false;
        }
    }
}

inline bool pattern_matches(const unsigned char *actual, const Pattern &pattern)
{
    for (unsigned int index = 0; index < pattern.size; ++index) {
        if (pattern.required[index] != 0 && actual[index] != pattern.bytes[index]) {
            return false;
        }
    }
    return true;
}

inline bool scan_pattern_range(unsigned char *begin, unsigned long size, const Pattern &pattern,
                               unsigned char **match)
{
    if (pattern.size > size) {
        return true;
    }

    unsigned int check_index = 0;
    while (check_index < pattern.size && pattern.required[check_index] == 0) {
        ++check_index;
    }
    if (check_index == pattern.size) {
        return false;
    }

    const unsigned long last = size - pattern.size;
    for (unsigned long offset = 0; offset <= last; ++offset) {
        if (begin[offset + check_index] != pattern.bytes[check_index] ||
            !pattern_matches(begin + offset, pattern)) {
            continue;
        }
        if (*match != nullptr) {
            return false;
        }
        *match = begin + offset;
    }
    return true;
}

} // namespace phoenix::platform
