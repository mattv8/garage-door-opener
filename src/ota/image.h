#pragma once

#include "ota/target.h"
#include "ota/version.h"
#include <cstddef>
#include <cstdio>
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

// The text signed for a target; the target leads, so a manifest signed for one target does not verify for another. Returns 0 for an invalid target or a manifest that is not well formed.
inline size_t signedText(const char* target, const Manifest& manifest, char* out, size_t capacity) {
    if (!out || !ota_detail::validTarget(target) || !wellFormed(manifest) ||
        manifest.size != static_cast<unsigned>(manifest.size)) return 0;
    const int length = std::snprintf(out, capacity, "%s\n%s\n%u\n%s\n", target, manifest.version,
                                     static_cast<unsigned>(manifest.size), manifest.digest);
    if (length <= 0 || static_cast<size_t>(length) >= capacity) return 0;
    return static_cast<size_t>(length);
}

bool valid(const Manifest& manifest);
enum class Result { Accepted, Invalid, Busy, Failed };
using Reader = int (*)(void*, char*, size_t);
// Accepted retains the update and relay-maintenance locks; the caller must reboot.
Result install(const Manifest& manifest, Reader reader, void* context);
}
