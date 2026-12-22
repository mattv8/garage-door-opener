#include "ota/image.h"
#include <cassert>
#include <climits>
#include <cstring>
#include <string>

int main() {
    image::Manifest manifest{};
    manifest.size = 123;
    std::strcpy(manifest.version, "2.0.0");
    std::memset(manifest.digest, 'a', 64);
    std::strcpy(manifest.signature, "signature");
    assert(image::wellFormed(manifest));
    assert(image::wellFormedAndNewer(manifest, "1.0.0"));
    assert(!image::wellFormedAndNewer(manifest, "2.0.0"));
    assert(!image::wellFormedAndNewer(manifest, "3.0.0"));
    std::strcpy(manifest.version, "1.0.0");
    assert(image::wellFormed(manifest));
    assert(!image::wellFormedAndNewer(manifest, "2.0.0"));
    std::strcpy(manifest.version, "01.0.0");
    assert(!image::wellFormed(manifest));
    std::strcpy(manifest.version, "2.0.0");
    manifest.size = 0;
    assert(!image::wellFormed(manifest));
    manifest.size = 123;
    manifest.digest[5] = 'G';
    assert(!image::wellFormed(manifest));
    manifest.digest[5] = 'a';
    std::memset(manifest.signature, 'x', sizeof(manifest.signature));
    assert(!image::wellFormed(manifest));
    std::memset(manifest.version, '1', sizeof(manifest.version));
    assert(!image::wellFormed(manifest));

    // Signed text: the target leads it, the rest is what released firmware signs.
    std::strcpy(manifest.version, "2.0.0");
    manifest.size = 123;
    std::memset(manifest.signature, 0, sizeof(manifest.signature));
    std::strcpy(manifest.signature, "signature");
    char text[160] = {};
    const std::string expected = std::string("tinypico\n2.0.0\n123\n") + std::string(64, 'a') + "\n";
    assert(image::signedText("tinypico", manifest, text, sizeof(text)) == 84);
    assert(expected == text);
    assert(image::signedText("esp32-mini-1", manifest, text, sizeof(text)) == 88);
    assert(std::strcmp(text, ("esp32-mini-1" + expected.substr(expected.find('\n'))).c_str()) == 0);

    assert(image::signedText(nullptr, manifest, text, sizeof(text)) == 0);
    assert(image::signedText("", manifest, text, sizeof(text)) == 0);
    assert(image::signedText("TinyPICO", manifest, text, sizeof(text)) == 0);
    assert(image::signedText("tinypico", manifest, text, 84) == 0);
    assert(image::signedText("tinypico", manifest, text, 85) == 84);
    std::strcpy(manifest.version, "2.0");
    assert(image::signedText("tinypico", manifest, text, sizeof(text)) == 0);
    std::strcpy(manifest.version, "2.0.0");
    manifest.size = 0;
    assert(image::signedText("tinypico", manifest, text, sizeof(text)) == 0);
    manifest.size = 123;
    if (sizeof(size_t) > sizeof(unsigned)) {
        manifest.size = static_cast<size_t>(UINT_MAX) + 1;
        assert(image::signedText("tinypico", manifest, text, sizeof(text)) == 0);
    }
    return 0;
}
