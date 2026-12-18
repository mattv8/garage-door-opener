#pragma once

#include <cstdint>

namespace boot_health {
constexpr uint32_t kStartupDelayMs = 2000;
constexpr uint32_t kRollbackTimeoutMs = 120000;

struct Inputs {
  uint32_t elapsedMs;
  bool relayInitialized;
  bool wifiConnected;
  bool mqttConfigured;
  bool mqttOnline;
  bool otaConfigured;
  bool otaHealthy;
  bool pendingVerification;
};

enum class Decision { Wait, Release, Confirm, Rollback };

inline Decision decide(const Inputs& input) {
  if (input.pendingVerification && input.elapsedMs >= kRollbackTimeoutMs) {
    return Decision::Rollback;
  }
  if (input.elapsedMs < kStartupDelayMs || !input.relayInitialized ||
      !input.wifiConnected || (input.mqttConfigured && !input.mqttOnline) ||
      ((input.otaConfigured || input.pendingVerification) && !input.otaHealthy)) {
    return Decision::Wait;
  }
  return input.pendingVerification ? Decision::Confirm : Decision::Release;
}
}  // namespace boot_health
