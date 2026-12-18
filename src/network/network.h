#pragma once

struct DeviceConfig;

namespace net {
// The configuration must remain alive and unchanged after begin().
void begin(const DeviceConfig& config);
void poll();
bool mqttOnline();
}
