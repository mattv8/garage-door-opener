#include "relay_controller.h"

#include <cstring>

#include "driver/gpio.h"
#include "driver/rmt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "pulse_state.h"

namespace relay {
namespace {
struct Output {
  const char* name;
  gpio_num_t pin;
  rmt_channel_t channel;
  uint32_t duration;
};
constexpr Output kOutputs[] = {
    {"door", GPIO_NUM_25, RMT_CHANNEL_0, 250},
    {"light", GPIO_NUM_27, RMT_CHANNEL_1, 250},
    {"lock", GPIO_NUM_32, RMT_CHANNEL_2, 2200},
};
constexpr uint32_t kTicksPerMs = 320;  // 80 MHz APB / divider 250
constexpr uint32_t kMaxTicks = 32767;
PulseState state;
SemaphoreHandle_t mutex = nullptr;
bool fault = false;

uint32_t nowMs() {
  return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

bool configure(const Output& output) {
  rmt_config_t config{};
  config.rmt_mode = RMT_MODE_TX;
  config.channel = output.channel;
  config.gpio_num = output.pin;
  config.clk_div = 250;
  config.mem_block_num = 1;
  config.tx_config.idle_output_en = true;
  config.tx_config.idle_level = RMT_IDLE_LEVEL_LOW;
  return rmt_config(&config) == ESP_OK &&
         rmt_driver_install(output.channel, 0, 0) == ESP_OK;
}

bool transmit(const Output& output) {
  // The asynchronous driver may retain this buffer until its ISR completes.
  static rmt_item32_t items[3][12]{};
  if (rmt_wait_tx_done(output.channel, 0) != ESP_OK) return false;
  auto* waveform = items[static_cast<unsigned>(output.channel)];
  uint32_t remaining = output.duration * kTicksPerMs;
  int count = 0;
  while (remaining > 0) {
    auto& item = waveform[count++];
    item.val = 0;
    const uint32_t first = remaining < kMaxTicks ? remaining : kMaxTicks;
    item.level0 = 1;
    item.duration0 = first;
    remaining -= first;
    if (remaining > 0) {
      const uint32_t second = remaining < kMaxTicks ? remaining : kMaxTicks;
      item.level1 = 1;
      item.duration1 = second;
      remaining -= second;
    } else {
      item.level1 = 0;
      item.duration1 = 1;
    }
  }
  return rmt_write_items(output.channel, waveform, count, false) == ESP_OK;
}
}  // namespace

bool begin() {
  if (mutex != nullptr) return false;
  for (const auto& output : kOutputs) {
    if (gpio_set_level(output.pin, 0) != ESP_OK ||
        gpio_set_direction(output.pin, GPIO_MODE_OUTPUT) != ESP_OK) {
      return false;
    }
  }
  mutex = xSemaphoreCreateMutex();
  if (mutex == nullptr) return false;
  for (const auto& output : kOutputs) {
    if (!configure(output)) {
      fault = true;
      return false;
    }
  }
  state.initialize();
  return true;
}

bool press(const char* name) {
  if (name == nullptr || mutex == nullptr ||
      xSemaphoreTake(mutex, 0) != pdTRUE) return false;
  bool accepted = false;
  for (const auto& output : kOutputs) {
    if (std::strcmp(name, output.name) != 0) continue;
    if (!fault && state.start(nowMs(), output.duration)) {
      if (transmit(output)) {
        // Conservatively measure cooldown from after the hardware starts.
        state.setStart(nowMs());
        accepted = true;
      } else {
        rmt_tx_stop(output.channel);
        gpio_set_level(output.pin, 0);
        fault = true;
      }
    }
    break;
  }
  xSemaphoreGive(mutex);
  return accepted;
}

bool inhibit() {
  if (mutex == nullptr || xSemaphoreTake(mutex, 0) != pdTRUE) return false;
  const bool result = !fault && state.inhibit(nowMs());
  xSemaphoreGive(mutex);
  return result;
}

void release() {
  if (mutex == nullptr) return;
  if (xSemaphoreTake(mutex, portMAX_DELAY) == pdTRUE) {
    state.release();
    xSemaphoreGive(mutex);
  }
}

void resume() {
  if (mutex == nullptr) return;
  if (xSemaphoreTake(mutex, portMAX_DELAY) == pdTRUE) {
    if (!fault) state.resume();
    xSemaphoreGive(mutex);
  }
}

bool ready() {
  if (mutex == nullptr || xSemaphoreTake(mutex, 0) != pdTRUE) return false;
  const bool result = !fault && state.ready();
  xSemaphoreGive(mutex);
  return result;
}
}  // namespace relay
