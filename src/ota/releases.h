#pragma once

#include <cstring>

namespace releases {
struct Status {
    char latest[32];
    bool installing;
};

void begin();
inline bool matchesCandidate(const char* requested, const char* candidate) {
    return requested && candidate && std::strcmp(requested, candidate) == 0;
}
bool requestInstall(const char* version);
Status status();
}
