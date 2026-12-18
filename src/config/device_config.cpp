#include "device_config.h"

#include <Preferences.h>
#include <WiFi.h>
#include <cJSON.h>
#include <esp_system.h>
#include <esp_ota_ops.h>
#include <mbedtls/pk.h>
#include <mbedtls/x509_crt.h>
#include <utility>

#include "control/relay_controller.h"
#include "firmware_version.h"
#include "ota/updater.h"
#include "validation.h"

extern bool mqttOnline();

bool validTlsIdentity(const String& cert, const String& key) {
  mbedtls_x509_crt certificate;
  mbedtls_pk_context privateKey;
  mbedtls_x509_crt_init(&certificate);
  mbedtls_pk_init(&privateKey);
  bool valid = mbedtls_x509_crt_parse(
      &certificate, reinterpret_cast<const unsigned char*>(cert.c_str()), cert.length() + 1) == 0 &&
      !certificate.next &&
      mbedtls_pk_parse_key(&privateKey, reinterpret_cast<const unsigned char*>(key.c_str()),
                           key.length() + 1, nullptr, 0) == 0 &&
      mbedtls_pk_can_do(&certificate.pk, MBEDTLS_PK_ECKEY) &&
      mbedtls_pk_can_do(&privateKey, MBEDTLS_PK_ECKEY) &&
      mbedtls_pk_ec(certificate.pk)->grp.id == MBEDTLS_ECP_DP_SECP256R1 &&
      mbedtls_pk_ec(privateKey)->grp.id == MBEDTLS_ECP_DP_SECP256R1 &&
      mbedtls_pk_check_pair(&certificate.pk, &privateKey) == 0;
  bool hostname = false;
  constexpr char host[] = "garage-controller.local";
  if (valid) {
    for (const mbedtls_x509_sequence* san = &certificate.subject_alt_names; san; san = san->next) {
      if (san->buf.tag == (MBEDTLS_ASN1_CONTEXT_SPECIFIC | MBEDTLS_X509_SAN_DNS_NAME) &&
          san->buf.len == sizeof(host) - 1 && memcmp(san->buf.p, host, sizeof(host) - 1) == 0) {
        hostname = true;
        break;
      }
    }
  }
  mbedtls_pk_free(&privateKey);
  mbedtls_x509_crt_free(&certificate);
  return valid && hostname;
}

namespace {
constexpr size_t kMaxLine = 16384;
DeviceConfig* current;
String line;
bool overflow = false;

bool field(cJSON* object, const char* name, String& destination, size_t maximum,
           bool required = false) {
  cJSON* item = cJSON_GetObjectItemCaseSensitive(object, name);
  if (!item) return !required;
  if (!cJSON_IsString(item) || !item->valuestring ||
      strlen(item->valuestring) > maximum) return false;
  destination = item->valuestring;
  return strcmp(destination.c_str(), item->valuestring) == 0;
}

bool decode(cJSON* root, DeviceConfig& config) {
  if (!cJSON_IsObject(root)) return false;
  cJSON* wifi = cJSON_GetObjectItemCaseSensitive(root, "wifi");
  if (wifi && (!cJSON_IsObject(wifi) ||
      !field(wifi, "ssid", config.ssid, 32, true) ||
      !field(wifi, "password", config.password, 63, true) ||
      config.ssid.isEmpty() || config.password.isEmpty())) return false;
  cJSON* mqtt = cJSON_GetObjectItemCaseSensitive(root, "mqtt");
  if (mqtt) {
    if (!cJSON_IsObject(mqtt) ||
        !field(mqtt, "host", config.mqttHost, 253, true) ||
        !field(mqtt, "user", config.mqttUser, 128, true) ||
        !field(mqtt, "password", config.mqttPassword, 256, true) ||
        !field(mqtt, "ca", config.ca, 8192, true) ||
        config.mqttHost.isEmpty() || config.mqttUser.isEmpty() ||
        config.mqttPassword.isEmpty() || config.ca.isEmpty()) return false;
    cJSON* port = cJSON_GetObjectItemCaseSensitive(mqtt, "port");
    if (!cJSON_IsNumber(port) || port->valuedouble != port->valueint ||
        port->valueint < 1 || port->valueint > 65535) return false;
    config.mqttPort = static_cast<uint16_t>(port->valueint);
  }
  cJSON* ota = cJSON_GetObjectItemCaseSensitive(root, "ota");
  if (ota && (!cJSON_IsObject(ota) ||
      !field(ota, "token", config.otaToken, 64, true) ||
      !field(ota, "cert", config.tlsCert, 4096, true) ||
      !field(ota, "key", config.tlsKey, 4096, true) ||
      config.otaToken.length() != 64 || config.tlsCert.isEmpty() ||
      config.tlsKey.isEmpty())) return false;
  if (ota) {
    if (!validTlsIdentity(config.tlsCert, config.tlsKey)) return false;
    for (size_t i = 0; i < config.otaToken.length(); ++i) {
      char ch = config.otaToken[i];
      if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) return false;
    }
  }
  return field(root, "ntp", config.ntp, 253);
}

cJSON* encode(const DeviceConfig& c) {
  cJSON* root = cJSON_CreateObject();
  cJSON* wifi = root ? cJSON_AddObjectToObject(root, "wifi") : nullptr;
  bool ok = wifi && cJSON_AddStringToObject(wifi, "ssid", c.ssid.c_str()) &&
      cJSON_AddStringToObject(wifi, "password", c.password.c_str());
  if (!c.mqttHost.isEmpty()) {
    cJSON* mqtt = ok ? cJSON_AddObjectToObject(root, "mqtt") : nullptr;
    ok = mqtt && cJSON_AddStringToObject(mqtt, "host", c.mqttHost.c_str()) &&
        cJSON_AddStringToObject(mqtt, "user", c.mqttUser.c_str()) &&
        cJSON_AddStringToObject(mqtt, "password", c.mqttPassword.c_str()) &&
        cJSON_AddStringToObject(mqtt, "ca", c.ca.c_str()) &&
        cJSON_AddNumberToObject(mqtt, "port", c.mqttPort);
  }
  if (!c.otaToken.isEmpty()) {
    cJSON* ota = ok ? cJSON_AddObjectToObject(root, "ota") : nullptr;
    ok = ota && cJSON_AddStringToObject(ota, "token", c.otaToken.c_str()) &&
        cJSON_AddStringToObject(ota, "cert", c.tlsCert.c_str()) &&
        cJSON_AddStringToObject(ota, "key", c.tlsKey.c_str());
  }
  ok = ok && cJSON_AddStringToObject(root, "ntp", c.ntp.c_str());
  if (!ok) { cJSON_Delete(root); return nullptr; }
  return root;
}

bool uniqueKeys(const cJSON* node) {
  if (cJSON_IsObject(node)) {
    for (const cJSON* a = node->child; a; a = a->next) {
      for (const cJSON* b = a->next; b; b = b->next) {
        if (a->string && b->string && strcmp(a->string, b->string) == 0) return false;
      }
    }
  }
  for (const cJSON* child = node->child; child; child = child->next) {
    if (!uniqueKeys(child)) return false;
  }
  return true;
}

cJSON* parse(const char* text, size_t size) {
  if (!provisioning::validEnvelope(text, size)) return nullptr;
  cJSON* root = cJSON_ParseWithOpts(text, nullptr, true);
  if (root && !uniqueKeys(root)) { cJSON_Delete(root); return nullptr; }
  return root;
}

bool sameConfig(const DeviceConfig& a, const DeviceConfig& b) {
  return a.ssid == b.ssid && a.password == b.password &&
      a.mqttHost == b.mqttHost && a.mqttUser == b.mqttUser &&
      a.mqttPassword == b.mqttPassword && a.ca == b.ca && a.ntp == b.ntp &&
      a.otaToken == b.otaToken && a.tlsCert == b.tlsCert &&
      a.tlsKey == b.tlsKey && a.mqttPort == b.mqttPort;
}

void status() {
  cJSON* root = cJSON_CreateObject();
  cJSON_AddBoolToObject(root, "connected", WiFi.status() == WL_CONNECTED);
  cJSON_AddStringToObject(root, "ip", WiFi.localIP().toString().c_str());
  cJSON_AddStringToObject(root, "version", FIRMWARE_VERSION);
  cJSON_AddBoolToObject(root, "mqtt", mqttOnline());
  esp_ota_img_states_t state;
  const esp_partition_t* partition = esp_ota_get_running_partition();
  if (partition && esp_ota_get_state_partition(partition, &state) == ESP_OK) {
    cJSON_AddBoolToObject(root, "ota_pending", state == ESP_OTA_IMG_PENDING_VERIFY);
  } else {
    cJSON_AddNullToObject(root, "ota_pending");
  }
  cJSON_AddBoolToObject(root, "ota_healthy", updater::healthy());
  cJSON_AddBoolToObject(root, "relay_ready", relay::ready());
  char* text = cJSON_PrintUnformatted(root);
  if (text) { Serial.println(text); cJSON_free(text); }
  cJSON_Delete(root);
}

void process(const String& input) {
  cJSON* root = parse(input.c_str(), input.length());
  if (!root || !cJSON_IsObject(root)) {
    cJSON_Delete(root);
    Serial.println("{\"error\":\"invalid\"}");
    return;
  }
  cJSON* command = cJSON_GetObjectItemCaseSensitive(root, "command");
  if (cJSON_IsString(command) && strcmp(command->valuestring, "status") == 0) {
    status();
    cJSON_Delete(root);
    return;
  }
  DeviceConfig updated = *current;
  bool valid = sameConfig(updated, *current) && cJSON_IsString(command) &&
      strcmp(command->valuestring, "configure") == 0 && decode(root, updated) &&
      !updated.ssid.isEmpty();
  cJSON_Delete(root);
  if (!valid) { Serial.println("{\"error\":\"invalid\"}"); return; }
  if (!relay::inhibit()) { Serial.println("{\"error\":\"busy\"}"); return; }
  cJSON* serialized = encode(updated);
  char* text = serialized ? cJSON_PrintUnformatted(serialized) : nullptr;
  Preferences prefs;
  bool saved = text && strlen(text) <= kMaxLine && prefs.begin("garage", false) &&
      prefs.putBytes("config", text, strlen(text)) == strlen(text);
  prefs.end();
  if (text) cJSON_free(text);
  cJSON_Delete(serialized);
  if (!saved) {
    relay::release();
    Serial.println("{\"error\":\"storage\"}");
    return;
  }
  Serial.println("{\"ok\":true}");
  Serial.flush();
  ESP.restart();
}
}

void provisioning::begin(DeviceConfig& config) {
  current = &config;
  Preferences prefs;
  if (!prefs.begin("garage", true)) return;
  size_t size = prefs.getBytesLength("config");
  if (!size || size > kMaxLine) { prefs.end(); return; }
  char* stored = static_cast<char*>(malloc(size + 1));
  if (!stored) { prefs.end(); return; }
  size_t read = prefs.getBytes("config", stored, size);
  prefs.end();
  stored[size] = '\0';
  cJSON* root = read == size ? parse(stored, size) : nullptr;
  free(stored);
  DeviceConfig loaded;
  if (root && decode(root, loaded)) config = std::move(loaded);
  cJSON_Delete(root);
}

void provisioning::poll() {
  while (Serial.available()) {
    char ch = static_cast<char>(Serial.read());
    if (ch == '\n') {
      if (overflow) Serial.println("{\"error\":\"too_large\"}");
      else if (!line.isEmpty()) process(line);
      line = "";
      overflow = false;
    } else if (!overflow) {
      if (line.length() >= kMaxLine) { line = ""; overflow = true; }
      else {
        size_t before = line.length();
        line += ch;
        if (line.length() != before + 1) { line = ""; overflow = true; }
      }
    }
  }
}
