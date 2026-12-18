#include "boot_health.h"

#include <cassert>
#include <cstdint>

int main() {
  boot_health::Inputs input{2000, true, true, false, false, false, false, false};
  using boot_health::Decision;
  assert(boot_health::decide(input) == Decision::Release);
  input.elapsedMs = 1999;
  assert(boot_health::decide(input) == Decision::Wait);
  input.elapsedMs = 2000;
  input.relayInitialized = false;
  assert(boot_health::decide(input) == Decision::Wait);
  input.relayInitialized = true;
  input.wifiConnected = false;
  assert(boot_health::decide(input) == Decision::Wait);
  input.wifiConnected = true;
  input.mqttConfigured = true;
  assert(boot_health::decide(input) == Decision::Wait);
  input.mqttOnline = true;
  assert(boot_health::decide(input) == Decision::Release);
  input.otaConfigured = true;
  assert(boot_health::decide(input) == Decision::Wait);
  input.otaHealthy = true;
  assert(boot_health::decide(input) == Decision::Release);
  input.pendingVerification = true;
  assert(boot_health::decide(input) == Decision::Confirm);
  input.otaConfigured = false;
  input.otaHealthy = false;
  assert(boot_health::decide(input) == Decision::Wait);
  input.elapsedMs = 120000;
  assert(boot_health::decide(input) == Decision::Rollback);
  input.otaHealthy = true;
  assert(boot_health::decide(input) == Decision::Rollback);
  input.pendingVerification = false;
  input.otaConfigured = false;
  assert(boot_health::decide(input) == Decision::Release);
}
