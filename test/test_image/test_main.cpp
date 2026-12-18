#include "ota/image.h"
#include <cassert>
#include <cstring>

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
}
