#pragma once

#include <cstddef>

namespace ota_detail {
// The device's 32-byte target buffer holds the name and its terminating NUL.
constexpr size_t kMaxTargetLength = 31;

// A target is a PlatformIO environment name: a-z, 0-9, '-' and '_', starting and ending with a letter or digit.
constexpr bool validTarget(const char* text) {
    if (!text || !text[0]) return false;
    size_t length = 0;
    for (const char* p = text; *p; ++p, ++length) {
        if (length == kMaxTargetLength) return false;
        const char c = *p;
        const bool alphanumeric = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        const bool edge = length == 0 || p[1] == '\0';
        if (!(alphanumeric || (!edge && (c == '-' || c == '_')))) return false;
    }
    return true;
}
}
