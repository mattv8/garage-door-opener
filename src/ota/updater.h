#pragma once

struct DeviceConfig;

namespace updater {
void begin(const DeviceConfig& config);
void poll();
bool healthy();
}
