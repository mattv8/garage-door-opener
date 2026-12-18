#pragma once

#include "ota/version.h"
#include <cstddef>
#include <cstring>

namespace image {
struct Manifest {
    char version[32];
    char digest[65];
    char signature[128];
    size_t size;
};

inline bool wellFormed(const Manifest& manifest) {
    uint32_t version[3];
    if (!manifest.size || !std::memchr(manifest.version, '\0', sizeof(manifest.version)) ||
        !std::memchr(manifest.signature, '\0', sizeof(manifest.signature)) ||
        !manifest.signature[0] || manifest.digest[64] != '\0' ||
        !ota_detail::parseVersion(manifest.version, version)) return false;
    for (size_t i = 0; i < 64; ++i) {
        const char c = manifest.digest[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

inline bool wellFormedAndNewer(const Manifest& manifest, const char* current) {
    return wellFormed(manifest) && ota_detail::newerVersion(manifest.version, current);
}

bool valid(const Manifest& manifest);
enum class Result { Accepted, Invalid, Busy, Failed };
using Reader = int (*)(void*, char*, size_t);
// Accepted retains the update and relay-maintenance locks; the caller must reboot.
Result install(const Manifest& manifest, Reader reader, void* context);
}
