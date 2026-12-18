#pragma once

#include <cstddef>
#include <cstring>

namespace relay_command {
inline const char* parse(const char* topic, size_t topicLength, const char* data,
                         size_t dataLength, size_t totalLength, size_t offset,
                         bool retained) {
  if (!topic || !data || retained || offset != 0 || dataLength != 5 ||
      totalLength != dataLength || std::memcmp(data, "PRESS", 5) != 0) {
    return nullptr;
  }
  constexpr const char* topics[] = {"garage/controller/command/door",
                                    "garage/controller/command/light",
                                    "garage/controller/command/lock"};
  constexpr const char* names[] = {"door", "light", "lock"};
  for (size_t i = 0; i < 3; ++i) {
    if (topicLength == std::strlen(topics[i]) &&
        std::memcmp(topic, topics[i], topicLength) == 0) {
      return names[i];
    }
  }
  return nullptr;
}
}
