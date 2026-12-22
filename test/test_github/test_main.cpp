#include "ota/github.h"
#include <cassert>
#include <cstring>
#include <initializer_list>

int main() {
    assert(std::strstr(github::diagnostic(github::Diagnostic::WorkerFailed), "worker"));
    assert(std::strstr(github::diagnostic(github::Diagnostic::ImageLength), "length"));
    assert(std::strstr(github::diagnostic(github::Diagnostic::InstallerBusy), "busy"));
    for (auto code : {github::Diagnostic::WorkerFailed, github::Diagnostic::ManifestDownload,
                      github::Diagnostic::ManifestInvalid, github::Diagnostic::ImageDownload,
                      github::Diagnostic::ImageLength, github::Diagnostic::InstallerInvalid,
                      github::Diagnostic::InstallerBusy, github::Diagnostic::InstallerFailed,
                      github::Diagnostic::Offline}) {
        const char* message = github::diagnostic(code);
        assert(std::strncmp(message, "\r\nOTA: ", 7) == 0);
        assert(std::strcmp(message + std::strlen(message) - 2, "\r\n") == 0);
        assert(!std::strstr(message, "://"));
    }
    assert(github::allowedUrl("https://github.com/mattv8/garage-door-opener/releases/download/v1.2.3/a"));
    assert(github::allowedUrl("https://release-assets.githubusercontent.com/a?token=abc"));
    assert(!github::allowedUrl("http://github.com/a"));
    assert(!github::allowedUrl("https://github.com.evil.example/a"));
    assert(!github::allowedUrl("https://github.com@evil.example/a"));
    assert(!github::allowedUrl("https://github.com:443/a"));
    assert(!github::allowedUrl("https://github.com/a\r\nX: bad"));
    assert(!github::allowedUrl("https://github.com"));
    assert(!github::allowedUrl("https://release-assets.githubusercontent.com.evil/a"));
    assert(github::validTargetAndSize("tinypico", "tinypico", 1234));
    assert(!github::validTargetAndSize("tinypico", "other", 1234));
    assert(!github::validTargetAndSize("tinypico", "esp32-mini-1", 1234));
    assert(!github::validTargetAndSize("tinypico", "tinypico2", 1234));
    assert(!github::validTargetAndSize("tinypico2", "tinypico", 1234));
    assert(!github::validTargetAndSize("tinypico", "tinypico-x", 1234));
    assert(github::validTargetAndSize("esp32-mini-1", "esp32-mini-1", 1234));
    assert(!github::validTargetAndSize(nullptr, "tinypico", 1234));
    assert(!github::validTargetAndSize("tinypico", nullptr, 1234));
    assert(!github::validTargetAndSize("TinyPICO", "TinyPICO", 1234));
    assert(!github::validTargetAndSize("tinypico", "tinypico", 0));
    assert(!github::validTargetAndSize("tinypico", "tinypico", 0x200001));
    assert(github::validTargetAndSize("tinypico", "tinypico", 1966080));
    assert(!github::validTargetAndSize("tinypico", "tinypico", 1966081));
    char url[256];
    assert(github::manifestUrl("tinypico", url, sizeof(url)));
    assert(std::strcmp(url, "https://github.com/mattv8/garage-door-opener/releases/latest/download/firmware-tinypico.bin.manifest.json") == 0);
    assert(github::manifestUrl("esp32-mini-1", url, sizeof(url)));
    assert(std::strcmp(url, "https://github.com/mattv8/garage-door-opener/releases/latest/download/firmware-esp32-mini-1.bin.manifest.json") == 0);
    assert(github::imageUrl("tinypico", "1.2.3", url, sizeof(url)));
    assert(std::strcmp(url, "https://github.com/mattv8/garage-door-opener/releases/download/v1.2.3/firmware-tinypico.bin") == 0);
    assert(github::imageUrl("esp32-mini-1", "1.2.3", url, sizeof(url)));
    assert(std::strcmp(url, "https://github.com/mattv8/garage-door-opener/releases/download/v1.2.3/firmware-esp32-mini-1.bin") == 0);
    assert(github::allowedUrl("https://github.com/mattv8/garage-door-opener/releases/latest/download/firmware-tinypico.bin.manifest.json"));
    assert(github::allowedUrl("https://github.com/mattv8/garage-door-opener/releases/download/v1.2.3/firmware-tinypico.bin"));
    assert(github::allowedUrl("https://github.com/mattv8/garage-door-opener/releases/latest/download/firmware-esp32-mini-1.bin.manifest.json"));
    assert(github::allowedUrl("https://github.com/mattv8/garage-door-opener/releases/download/v1.2.3/firmware-esp32-mini-1.bin"));
    assert(!github::manifestUrl("TinyPICO", url, sizeof(url)));
    assert(!github::manifestUrl(nullptr, url, sizeof(url)));
    assert(!github::imageUrl("-tinypico", "1.2.3", url, sizeof(url)));
    assert(!github::imageUrl("tinypico", "1.2", url, sizeof(url)));
    assert(!github::imageUrl("tinypico", "1.2.3/x", url, sizeof(url)));
    assert(!github::imageUrl("tinypico", nullptr, url, sizeof(url)));
    const char manifestText[] = "https://github.com/mattv8/garage-door-opener/releases/latest/download/firmware-tinypico.bin.manifest.json";
    assert(github::manifestUrl("tinypico", url, sizeof(manifestText)));
    assert(!github::manifestUrl("tinypico", url, sizeof(manifestText) - 1));
    const char imageUrlText[] = "https://github.com/mattv8/garage-door-opener/releases/download/v1.2.3/firmware-tinypico.bin";
    assert(github::imageUrl("tinypico", "1.2.3", url, sizeof(imageUrlText)));
    assert(!github::imageUrl("tinypico", "1.2.3", url, sizeof(imageUrlText) - 1));
    assert(github::boundedJsonDepth("{\"x\":[{}]}"));
    assert(github::boundedJsonDepth("{\"x\":\"[[[[[[[[[[\"}"));
    assert(!github::boundedJsonDepth("[[[[[[[[[0]]]]]]]]]"));
    image::Manifest cached{};
    image::Manifest candidate{};
    char latest[32] = "1.0.0";
    candidate.size = 42;
    std::strcpy(candidate.version, "1.1.0");
    std::memset(candidate.digest, 'a', 64);
    std::strcpy(candidate.signature, "signature");
    github::setCandidate(candidate, "1.0.0", cached, latest);
    assert(cached.size == 42 && std::strcmp(latest, "1.1.0") == 0);
    std::strcpy(candidate.version, "1.0.0");
    github::setCandidate(candidate, "1.0.0", cached, latest);
    assert(cached.size == 0 && std::strcmp(latest, "1.0.0") == 0);
    std::strcpy(candidate.version, "0.9.0");
    github::setCandidate(candidate, "1.0.0", cached, latest);
    assert(cached.size == 0 && std::strcmp(latest, "1.0.0") == 0);
}
