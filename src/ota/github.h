#pragma once

#include "ota/image.h"
#include "ota/target.h"
#include "ota/version.h"
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace github {
constexpr size_t kMaxImageSize = 1966080;

enum class Diagnostic {
    WorkerFailed, ManifestDownload, ManifestInvalid, ImageDownload, ImageLength,
    InstallerInvalid, InstallerBusy, InstallerFailed, Offline
};

inline const char* diagnostic(Diagnostic code) {
    switch (code) {
        case Diagnostic::WorkerFailed: return "\r\nOTA: worker creation failed; restart and check memory\r\n";
        case Diagnostic::ManifestDownload: return "\r\nOTA: manifest download failed; check network and TLS\r\n";
        case Diagnostic::ManifestInvalid: return "\r\nOTA: manifest incomplete or invalid; check release asset and signature\r\n";
        case Diagnostic::ImageDownload: return "\r\nOTA: firmware download failed; check network and release asset\r\n";
        case Diagnostic::ImageLength: return "\r\nOTA: firmware length mismatch; check release asset\r\n";
        case Diagnostic::InstallerInvalid: return "\r\nOTA: installer rejected manifest or partition\r\n";
        case Diagnostic::InstallerBusy: return "\r\nOTA: installer busy; retry after relay or update completes\r\n";
        case Diagnostic::InstallerFailed: return "\r\nOTA: firmware transfer, verification or flash failed; retry\r\n";
        case Diagnostic::Offline: return "\r\nOTA: network unavailable; retry when connected\r\n";
    }
    return "\r\nOTA: unknown failure\r\n";
}

inline bool allowedUrl(const char* url) {
    if (!url || std::strncmp(url, "https://", 8) != 0) return false;
    const char* host = url + 8;
    const char* path = std::strchr(host, '/');
    if (!path) return false;
    const size_t length = static_cast<size_t>(path - host);
    const bool allowed = (length == 10 && std::strncmp(host, "github.com", length) == 0) ||
        (length == 36 && std::strncmp(host, "release-assets.githubusercontent.com", length) == 0);
    if (!allowed) return false;
    for (const char* p = path; *p; ++p) {
        if (static_cast<unsigned char>(*p) <= 0x20 || *p == 0x7f || *p == '\\') return false;
    }
    return true;
}

inline bool validTargetAndSize(const char* target, const char* expected, size_t size) {
    return target && ota_detail::validTarget(expected) && std::strcmp(target, expected) == 0 &&
           size > 0 && size <= kMaxImageSize;
}

// Release assets are named by target: firmware-<target>.bin and its manifest.
constexpr char kReleaseBase[] = "https://github.com/mattv8/garage-door-opener/releases/";

inline bool manifestUrl(const char* target, char* out, size_t capacity) {
    if (!out || !ota_detail::validTarget(target)) return false;
    const int n = std::snprintf(out, capacity, "%slatest/download/firmware-%s.bin.manifest.json",
                                kReleaseBase, target);
    return n > 0 && static_cast<size_t>(n) < capacity;
}

inline bool imageUrl(const char* target, const char* version, char* out, size_t capacity) {
    uint32_t parts[3];
    if (!out || !ota_detail::validTarget(target) || !ota_detail::parseVersion(version, parts)) return false;
    const int n = std::snprintf(out, capacity, "%sdownload/v%s/firmware-%s.bin", kReleaseBase, version, target);
    return n > 0 && static_cast<size_t>(n) < capacity;
}

// Only pass manifests already authenticated by image::valid.
inline void setCandidate(const image::Manifest& verified, const char* installed,
                         image::Manifest& candidate, char (&latest)[32]) {
    if (image::wellFormedAndNewer(verified, installed)) {
        candidate = verified;
        std::strcpy(latest, verified.version);
    } else {
        candidate = {};
        std::strcpy(latest, installed);
    }
}

inline bool boundedJsonDepth(const char* text) {
    unsigned depth = 0;
    bool quoted = false;
    bool escaped = false;
    for (const char* p = text; *p; ++p) {
        if (quoted) {
            if (escaped) escaped = false;
            else if (*p == '\\') escaped = true;
            else if (*p == '"') quoted = false;
        } else if (*p == '"') {
            quoted = true;
        } else if (*p == '{' || *p == '[') {
            if (++depth > 8) return false;
        } else if (*p == '}' || *p == ']') {
            if (!depth) return false;
            --depth;
        }
    }
    return depth == 0 && !quoted;
}
}
