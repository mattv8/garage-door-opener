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
    assert(github::validTargetAndSize("tinypico", 1234));
    assert(!github::validTargetAndSize("other", 1234));
    assert(!github::validTargetAndSize("tinypico", 0));
    assert(!github::validTargetAndSize("tinypico", 0x200001));
    assert(github::validTargetAndSize("tinypico", 1966080));
    assert(!github::validTargetAndSize("tinypico", 1966081));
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
