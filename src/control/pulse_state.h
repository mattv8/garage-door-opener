#pragma once

#include <cstdint>

namespace relay {

// Callers serialize access. Times are monotonic milliseconds modulo 2^32.
class PulseState {
 public:
  void initialize() { initialized_ = true; }
  bool ready() const { return initialized_ && !bootInhibited_ && !maintenance_; }
  void resume() { if (initialized_) bootInhibited_ = false; }
  void release() { maintenance_ = false; }

  bool inhibit(uint32_t now) {
    if (!initialized_ || maintenance_ || busy(now)) return false;
    maintenance_ = true;
    return true;
  }

  bool start(uint32_t now, uint32_t duration) {
    if (!ready() || busy(now)) return false;
    if (hasPulse_ && now - start_ < duration_ + kCooldownMs + kMarginMs) return false;
    if (count_ == kRateLimit && now - presses_[next_] < kRateWindowMs + kMarginMs) return false;
    start_ = now;
    duration_ = duration;
    hasPulse_ = true;
    presses_[next_] = now;
    next_ = (next_ + 1) % kRateLimit;
    if (count_ < kRateLimit) ++count_;
    return true;
  }

  void setStart(uint32_t now) {
    start_ = now;
    presses_[(next_ + kRateLimit - 1) % kRateLimit] = now;
  }

 private:
  bool busy(uint32_t now) const {
    return hasPulse_ && now - start_ < duration_ + kMarginMs;
  }

  static constexpr uint32_t kCooldownMs = 2000;
  static constexpr uint32_t kMarginMs = 1;
  static constexpr uint32_t kRateWindowMs = 60000;
  static constexpr unsigned kRateLimit = 6;
  bool initialized_ = false;
  bool bootInhibited_ = true;
  bool maintenance_ = false;
  bool hasPulse_ = false;
  uint32_t start_ = 0;
  uint32_t duration_ = 0;
  uint32_t presses_[kRateLimit]{};
  unsigned next_ = 0;
  unsigned count_ = 0;
};

}  // namespace relay
