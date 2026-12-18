#pragma once

#include <cstddef>
#include <cstring>
#include "ota/version.h"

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

namespace update_command {
inline bool parse(const char* topic, size_t topicLength, const char* data,
                  size_t dataLength, size_t totalLength, size_t offset,
                  bool retained, int qos, char (&version)[32]) {
  constexpr char expectedTopic[] = "garage/controller/command/update";
  constexpr size_t prefixLength = 8;
  if (!topic || !data || retained || qos != 0 || offset != 0 ||
      dataLength <= prefixLength || dataLength - prefixLength >= sizeof(version) ||
      totalLength != dataLength || topicLength != sizeof(expectedTopic) - 1 ||
      std::memcmp(topic, expectedTopic, topicLength) != 0 ||
      std::memcmp(data, "INSTALL:", prefixLength) != 0 ||
      std::memchr(data + prefixLength, '\0', dataLength - prefixLength)) return false;
  std::memcpy(version, data + prefixLength, dataLength - prefixLength);
  version[dataLength - prefixLength] = '\0';
  uint32_t parts[3];
  return ota_detail::parseVersion(version, parts);
}
}
