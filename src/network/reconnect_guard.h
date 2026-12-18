#pragma once

#include <cstddef>
#include <cstdint>

namespace reconnect_guard {
class Guard {
 public:
  void subscribed(uint32_t now) { started_ = now; active_ = true; elapsed_ = false; }
  void reset() { active_ = false; elapsed_ = false; }
  bool ready(uint32_t now) {
    const uint32_t delta = now - started_;
    if (active_ && delta >= 3000 && delta < 0x80000000U) elapsed_ = true;
    return active_ && elapsed_;
  }
 private:
  uint32_t started_ = 0;
  bool active_ = false;
  bool elapsed_ = false;
};

inline bool accepted(const char* data, size_t length) {
  return data && length == 1 && static_cast<unsigned char>(data[0]) == 0;
}
}
