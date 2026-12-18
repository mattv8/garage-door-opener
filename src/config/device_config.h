#pragma once

#include <Arduino.h>

struct DeviceConfig {
  String ssid, password, mqttHost, mqttUser, mqttPassword, ca, ntp;
  String otaToken, tlsCert, tlsKey;
  uint16_t mqttPort = 8883;
};

bool validTlsIdentity(const String& cert, const String& key);

namespace provisioning {
void begin(DeviceConfig& config);
void poll();
}
