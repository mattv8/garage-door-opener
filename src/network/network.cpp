#include "network/network.h"

#include <Arduino.h>
#include <ESPmDNS.h>
#include <WiFi.h>
#include <esp_system.h>
#include <mqtt_client.h>
#include <time.h>

#include "config/device_config.h"
#include "control/relay_controller.h"
#include "firmware_version.h"
#include "network/admission.h"
#include "network/command.h"
#include "network/reconnect_guard.h"
#include "ota/releases.h"

namespace {
constexpr char kAvailability[] = "garage/controller/availability";
constexpr char kHaStatus[] = "homeassistant/status";
constexpr uint32_t kWifiRetry = 10000;
constexpr uint32_t kMaxWifiRetry = 60000;
constexpr uint32_t kMqttRetry = 10000;
constexpr uint32_t kDiagnosticsInterval = 60000;
constexpr time_t kValidTime = 1609459200;
const DeviceConfig* settings = nullptr;
esp_mqtt_client_handle_t client = nullptr;
portMUX_TYPE stateLock = portMUX_INITIALIZER_UNLOCKED;
class AdmissionMutex {
 public:
  bool begin() { handle_ = xSemaphoreCreateMutex(); return handle_ != nullptr; }
  void lock() { xSemaphoreTake(handle_, portMAX_DELAY); }
  void unlock() { xSemaphoreGive(handle_); }
 private:
  SemaphoreHandle_t handle_ = nullptr;
};
AdmissionMutex admissionMutex;
bool admissionAvailable = false;
bool connected = false;
uint32_t connectedSince = 0;
bool subscribed = false;
bool subscriptionsValid = false;
uint32_t wifiGeneration = 0;
bool discoveryPending = false;
reconnect_guard::Guard reconnectGuard;
int commandSubscription = -1;
int haSubscription = -1;
bool commandAcknowledged = false;
bool haAcknowledged = false;
bool wifiWasConnected = false;
bool mdnsStarted = false;
bool availabilityOnline = false;
uint32_t wifiAttempt = 0;
uint32_t wifiRetryDelay = kWifiRetry;
uint32_t mqttAttempt = 0;
uint32_t lastDiagnostics = 0;

bool elapsed(uint32_t now, uint32_t previous, uint32_t interval) {
  return static_cast<uint32_t>(now - previous) >= interval;
}

bool mqttConfigured() {
  return settings->mqttHost.length() && settings->mqttPort &&
         settings->mqttUser.length() && settings->mqttPassword.length() &&
         settings->ca.length();
}

void publish(const char* topic, const char* value, bool retain = true) {
  esp_mqtt_client_publish(client, topic, value, 0, 0, retain ? 1 : 0);
}

void discovery() {
  const char* names[] = {"door", "light", "lock"};
  for (const char* name : names) {
    char topic[96];
    char payload[512];
    snprintf(topic, sizeof(topic), "homeassistant/button/garage_controller_%s/config", name);
    snprintf(payload, sizeof(payload),
             "{\"name\":\"Garage %s\",\"unique_id\":\"garage_controller_%s\","
             "\"command_topic\":\"garage/controller/command/%s\","
             "\"payload_press\":\"PRESS\",\"availability_topic\":\"%s\","
             "\"device\":{\"identifiers\":[\"garage_controller\"],\"name\":\"Garage controller\"}}",
             name, name, name, kAvailability);
    publish(topic, payload);
  }
  const char* sensors[] = {"rssi", "uptime", "firmware", "ip", "reset_reason"};
  for (const char* name : sensors) {
    char topic[112];
    char payload[512];
    snprintf(topic, sizeof(topic), "homeassistant/sensor/garage_controller_%s/config", name);
    snprintf(payload, sizeof(payload),
             "{\"name\":\"Garage %s\",\"unique_id\":\"garage_controller_%s\","
             "\"state_topic\":\"garage/controller/diagnostics/%s\","
             "\"availability_topic\":\"%s\",\"entity_category\":\"diagnostic\","
             "\"device\":{\"identifiers\":[\"garage_controller\"],\"name\":\"Garage controller\"}}",
             name, name, name, kAvailability);
    publish(topic, payload);
  }
}

bool updateDiscovery(const char* version) {
  char payload[512];
  snprintf(payload, sizeof(payload),
           "{\"name\":\"Garage firmware update\",\"unique_id\":\"garage_controller_update\","
           "\"device_class\":\"firmware\",\"state_topic\":\"garage/controller/update/%s/state\","
           "\"command_topic\":\"garage/controller/command/update\",\"payload_install\":\"INSTALL:%s\","
           "\"availability_topic\":\"garage/controller/availability\","
           "\"device\":{\"identifiers\":[\"garage_controller\"],\"name\":\"Garage controller\"}}",
           version, version);
  return esp_mqtt_client_publish(client, "homeassistant/update/garage_controller_firmware/config",
                                 payload, 0, 1, 1) >= 0;
}

bool updateState(const releases::Status& status) {
  char topic[96];
  char payload[320];
  snprintf(topic, sizeof(topic), "garage/controller/update/%s/state", status.latest);
  snprintf(payload, sizeof(payload),
           "{\"installed_version\":\"%s\",\"latest_version\":\"%s\","
           "\"release_url\":\"https://github.com/mattv8/garage-door-opener/releases/tag/v%s\","
           "\"in_progress\":%s}",
           FIRMWARE_VERSION, status.latest, status.latest, status.installing ? "true" : "false");
  return esp_mqtt_client_publish(client, topic, payload, 0, 1, 1) >= 0;
}

void diagnostics(uint32_t now) {
  char value[32];
  snprintf(value, sizeof(value), "%d", WiFi.RSSI());
  publish("garage/controller/diagnostics/rssi", value);
  snprintf(value, sizeof(value), "%lu", static_cast<unsigned long>(now / 1000));
  publish("garage/controller/diagnostics/uptime", value);
  publish("garage/controller/diagnostics/firmware", FIRMWARE_VERSION);
  publish("garage/controller/diagnostics/ip", WiFi.localIP().toString().c_str());
  snprintf(value, sizeof(value), "%d", static_cast<int>(esp_reset_reason()));
  publish("garage/controller/diagnostics/reset_reason", value);
}

void mqttEvent(void*, esp_event_base_t, int32_t eventId, void* eventData) {
  auto* event = static_cast<esp_mqtt_event_handle_t>(eventData);
  if (eventId == MQTT_EVENT_CONNECTED) {
    portENTER_CRITICAL(&stateLock);
    const uint32_t connectionGeneration = wifiGeneration;
    portEXIT_CRITICAL(&stateLock);
    const int commands = esp_mqtt_client_subscribe(client, "garage/controller/command/+", 0);
    const int ha = esp_mqtt_client_subscribe(client, kHaStatus, 0);
    const bool wifiConnected = WiFi.status() == WL_CONNECTED;
    portENTER_CRITICAL(&stateLock);
    connected = true;
    connectedSince = millis();
    subscribed = false;
    subscriptionsValid = wifiConnected && connectionGeneration == wifiGeneration;
    reconnectGuard.reset();
    commandSubscription = commands;
    haSubscription = ha;
    commandAcknowledged = false;
    haAcknowledged = false;
    portEXIT_CRITICAL(&stateLock);
  } else if (eventId == MQTT_EVENT_DISCONNECTED || eventId == MQTT_EVENT_ERROR) {
    portENTER_CRITICAL(&stateLock);
    connected = false;
    subscribed = false;
    subscriptionsValid = false;
    reconnectGuard.reset();
    portEXIT_CRITICAL(&stateLock);
  } else if (eventId == MQTT_EVENT_SUBSCRIBED) {
    portENTER_CRITICAL(&stateLock);
    const bool accepted = subscriptionsValid && reconnect_guard::accepted(event->data, event->data_len);
    if (event->msg_id == commandSubscription && commandSubscription >= 0) commandAcknowledged = accepted;
    if (event->msg_id == haSubscription && haSubscription >= 0) haAcknowledged = accepted;
    const bool wasSubscribed = subscribed;
    subscribed = subscriptionsValid && commandAcknowledged && haAcknowledged;
    if (subscribed && !wasSubscribed) {
      reconnectGuard.subscribed(millis());
      discoveryPending = true;
    } else if (!subscribed) {
      reconnectGuard.reset();
    }
    portEXIT_CRITICAL(&stateLock);
  } else if (eventId == MQTT_EVENT_DATA) {
    char version[32]{};
    const bool install = update_command::parse(event->topic, event->topic_len, event->data,
                                               event->data_len, event->total_data_len,
                                               event->current_data_offset, event->retain, event->qos,
                                               version);
    if (install) {
      admission::press(admissionMutex, [] {
        portENTER_CRITICAL(&stateLock);
        const bool guardReady = connected && subscribed && reconnectGuard.ready(millis());
        portEXIT_CRITICAL(&stateLock);
        return guardReady && WiFi.status() == WL_CONNECTED && relay::ready();
      }, [&version] { return releases::requestInstall(version); });
      return;
    }
    const char* name = relay_command::parse(event->topic, event->topic_len, event->data,
                                            event->data_len, event->total_data_len,
                                            event->current_data_offset, event->retain);
    const bool accepted = name && event->qos == 0 &&
        admission::press(admissionMutex, [] {
          portENTER_CRITICAL(&stateLock);
          const bool guardReady = connected && subscribed && reconnectGuard.ready(millis());
          portEXIT_CRITICAL(&stateLock);
          return guardReady && WiFi.status() == WL_CONNECTED;
        }, [name] { return relay::press(name); });
    if (accepted) {
      publish("garage/controller/event/press", name, false);
    } else if (event->topic && event->topic_len == static_cast<int>(strlen(kHaStatus)) &&
               memcmp(event->topic, kHaStatus, event->topic_len) == 0 &&
               event->data_len == 6 && event->total_data_len == 6 &&
               event->current_data_offset == 0 && memcmp(event->data, "online", 6) == 0) {
      portENTER_CRITICAL(&stateLock);
      discoveryPending = true;
      portEXIT_CRITICAL(&stateLock);
    }
  }
}

void startMqtt() {
  esp_mqtt_client_config_t cfg = {};
  cfg.host = settings->mqttHost.c_str();
  cfg.port = settings->mqttPort;
  cfg.transport = MQTT_TRANSPORT_OVER_SSL;
  cfg.cert_pem = settings->ca.c_str();
  cfg.username = settings->mqttUser.c_str();
  cfg.password = settings->mqttPassword.c_str();
  cfg.client_id = "garage_controller";
  cfg.lwt_topic = kAvailability;
  cfg.lwt_msg = "offline";
  cfg.lwt_qos = 0;
  cfg.lwt_retain = 1;
  cfg.disable_auto_reconnect = true;
  cfg.network_timeout_ms = 2000;
  client = esp_mqtt_client_init(&cfg);
  if (!client) return;
  if (esp_mqtt_client_register_event(client, MQTT_EVENT_ANY, mqttEvent, nullptr) != ESP_OK ||
      esp_mqtt_client_start(client) != ESP_OK) {
    esp_mqtt_client_destroy(client);
    client = nullptr;
  }
}

void mqttTask(void*) {
  bool attempted = false;
  releases::Status lastUpdate = {};
  bool updatePublished = false;
  bool updateDiscoveryPublished = false;
  for (;;) {
    const uint32_t now = millis();
    if (WiFi.status() != WL_CONNECTED || !mqttConfigured() || time(nullptr) < kValidTime) {
      availabilityOnline = false;
      updatePublished = false;
      updateDiscoveryPublished = false;
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    if (!client && (!attempted || elapsed(now, mqttAttempt, kMqttRetry))) {
      attempted = true;
      mqttAttempt = now;
      startMqtt();
    } else if (client && !net::mqttOnline()) {
      portENTER_CRITICAL(&stateLock);
      const bool isConnected = connected;
      const bool connectionTimedOut = elapsed(millis(), connectedSince, kMqttRetry);
      portEXIT_CRITICAL(&stateLock);
      if (elapsed(now, mqttAttempt, kMqttRetry) &&
          (!isConnected || connectionTimedOut)) {
        mqttAttempt = now;
        if (isConnected) {
          publish(kAvailability, "offline");
          esp_mqtt_client_disconnect(client);
        } else {
          esp_mqtt_client_reconnect(client);
        }
      }
    }
    if (!client || !net::mqttOnline()) {
      availabilityOnline = false;
      updatePublished = false;
      updateDiscoveryPublished = false;
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    portENTER_CRITICAL(&stateLock);
    const bool sendDiscovery = discoveryPending;
    discoveryPending = false;
    const bool guardReady = connected && subscribed && reconnectGuard.ready(millis());
    portEXIT_CRITICAL(&stateLock);
    if (sendDiscovery) discovery();
    const releases::Status update = releases::status();
    const bool versionChanged = strcmp(update.latest, lastUpdate.latest) != 0;
    if (sendDiscovery || versionChanged) updateDiscoveryPublished = false;
    if (sendDiscovery || versionChanged || update.installing != lastUpdate.installing)
      updatePublished = false;
    lastUpdate = update;
    if (!updatePublished) updatePublished = updateState(update);
    if (updatePublished && !updateDiscoveryPublished)
      updateDiscoveryPublished = updateDiscovery(update.latest);
    const bool shouldBeOnline = guardReady && net::mqttOnline() && relay::ready();
    if (shouldBeOnline != availabilityOnline || sendDiscovery) {
      publish(kAvailability, shouldBeOnline ? "online" : "offline");
      availabilityOnline = shouldBeOnline;
    }
    if (sendDiscovery || elapsed(now, lastDiagnostics, kDiagnosticsInterval)) {
      diagnostics(now);
      lastDiagnostics = now;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
}
}

namespace net {
void begin(const DeviceConfig& config) {
  settings = &config;
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);
  if (settings->ssid.length()) WiFi.begin(settings->ssid.c_str(), settings->password.c_str());
  wifiAttempt = millis();
  admissionAvailable = admissionMutex.begin();
  if (admissionAvailable) xTaskCreate(mqttTask, "network-mqtt", 6144, nullptr, 1, nullptr);
}

bool mqttOnline() {
  portENTER_CRITICAL(&stateLock);
  const bool online = connected && subscribed;
  portEXIT_CRITICAL(&stateLock);
  return online && WiFi.status() == WL_CONNECTED;
}

void poll() {
  const uint32_t now = millis();
  if (WiFi.status() != WL_CONNECTED) {
    if (wifiWasConnected) {
      wifiWasConnected = false;
      mdnsStarted = false;
      if (admissionAvailable) admission::invalidate(admissionMutex, [] {
        portENTER_CRITICAL(&stateLock);
        ++wifiGeneration;
        subscribed = false;
        subscriptionsValid = false;
        commandAcknowledged = false;
        haAcknowledged = false;
        reconnectGuard.reset();
        portEXIT_CRITICAL(&stateLock);
      });
      MDNS.end();
    }
    if (settings->ssid.length() && elapsed(now, wifiAttempt, wifiRetryDelay)) {
      wifiAttempt = now;
      WiFi.disconnect();
      WiFi.begin(settings->ssid.c_str(), settings->password.c_str());
      wifiRetryDelay = min(wifiRetryDelay * 2, kMaxWifiRetry);
    }
    return;
  }
  if (!wifiWasConnected) {
    wifiWasConnected = true;
    wifiRetryDelay = kWifiRetry;
    mdnsStarted = MDNS.begin("garage-controller");
    configTime(0, 0, settings->ntp.length() ? settings->ntp.c_str() : "pool.ntp.org");
  }
  if (!mdnsStarted && elapsed(now, wifiAttempt, kWifiRetry)) {
    wifiAttempt = now;
    mdnsStarted = MDNS.begin("garage-controller");
  }
}
}
