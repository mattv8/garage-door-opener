#pragma once
#include <cstdint>

namespace ota_detail {
inline bool parseVersion(const char* text, uint32_t (&parts)[3]) {
    if (!text) return false;
    for (unsigned i = 0; i < 3; ++i) {
        if (*text < '0' || *text > '9') return false;
        bool leadingZero = *text == '0';
        unsigned digits = 0;
        parts[i] = 0;
        while (*text >= '0' && *text <= '9') {
            if (++digits > 9 || (leadingZero && digits > 1)) return false;
            parts[i] = parts[i] * 10 + static_cast<unsigned>(*text++ - '0');
        }
        if (i < 2) {
            if (*text++ != '.') return false;
        } else if (*text != '\0') {
            return false;
        }
    }
    return true;
}

inline bool newerVersion(const char* candidate, const char* current) {
    uint32_t next[3], installed[3];
    if (!parseVersion(candidate, next) || !parseVersion(current, installed)) return false;
    for (unsigned i = 0; i < 3; ++i) {
        if (next[i] != installed[i]) return next[i] > installed[i];
    }
    return false;
}
}
