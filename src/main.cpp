#include <Arduino.h>
#include <WiFi.h>
#include <esp_ota_ops.h>

#include "boot_health.h"
#include "config/device_config.h"
#include "control/relay_controller.h"
#include "network/network.h"
#include "ota/releases.h"
#include "ota/updater.h"

namespace {
DeviceConfig config;
bool relayInitialized = false;
bool bootReleased = false;
bool pendingVerification = false;
uint32_t bootStarted = 0;

bool wifiConfigured() {
  return config.ssid.length() != 0;
}

bool mqttConfigured() {
  return config.mqttHost.length() != 0;
}

void checkBootHealth() {
  if (bootReleased) return;
  const boot_health::Inputs inputs{
      millis() - bootStarted, relayInitialized,
      wifiConfigured() && WiFi.status() == WL_CONNECTED,
      mqttConfigured(), net::mqttOnline(),
      !config.tlsCert.isEmpty() || !config.tlsKey.isEmpty() || !config.otaToken.isEmpty(),
      updater::healthy(), pendingVerification};

  switch (boot_health::decide(inputs)) {
    case boot_health::Decision::Confirm:
      if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
        pendingVerification = false;
        relay::resume();
        bootReleased = true;
      }
      break;
    case boot_health::Decision::Release:
      relay::resume();
      bootReleased = true;
      break;
    case boot_health::Decision::Rollback:
      relay::inhibit();
      esp_ota_mark_app_invalid_rollback_and_reboot();
      ESP.restart();
      break;
    case boot_health::Decision::Wait:
      break;
  }
}
}  // namespace

// Arduino's weak hook is defined in C, before setup() is called.
extern "C" bool verifyRollbackLater() { return true; }

bool mqttOnline() { return net::mqttOnline(); }

void setup() {
  relayInitialized = relay::begin();
  bootStarted = millis();
  Serial.setRxBufferSize(4096);
  Serial.begin(115200);
  provisioning::begin(config);

  const esp_partition_t* running = esp_ota_get_running_partition();
  esp_ota_img_states_t state;
  pendingVerification = running != nullptr &&
      esp_ota_get_state_partition(running, &state) == ESP_OK &&
      state == ESP_OTA_IMG_PENDING_VERIFY;

  net::begin(config);
  updater::begin(config);
  if (wifiConfigured() && mqttConfigured()) releases::begin();
  enableLoopWDT();
}

void loop() {
  provisioning::poll();
  net::poll();
  updater::poll();
  checkBootHealth();
  delay(1);
}
