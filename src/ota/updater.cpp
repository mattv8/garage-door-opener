#include "ota/updater.h"
#include "ota/maintenance.h"
#include "ota/version.h"
#include "config/device_config.h"
#include "control/relay_controller.h"
#include "firmware_version.h"
#include "ota_public_key.h"

#include <Arduino.h>
#include <esp_https_server.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <mbedtls/base64.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <cstdio>
#include <cstring>

namespace {
httpd_handle_t server = nullptr;
String certificate, privateKey, token;
portMUX_TYPE updateMux = portMUX_INITIALIZER_UNLOCKED;
bool updating = false;
constexpr uint32_t kMaxUploadMs = 120000;
const volatile char imageMarker[] = "garage-door-opener:firmware-version:" FIRMWARE_VERSION;

bool takeUpdate() {
    portENTER_CRITICAL(&updateMux);
    bool available = !updating;
    if (available) updating = true;
    portEXIT_CRITICAL(&updateMux);
    return available;
}

void releaseUpdate() {
    portENTER_CRITICAL(&updateMux);
    updating = false;
    portEXIT_CRITICAL(&updateMux);
}

bool header(httpd_req_t* request, const char* name, char* value, size_t capacity) {
    const size_t length = httpd_req_get_hdr_value_len(request, name);
    return length && length < capacity &&
           httpd_req_get_hdr_value_str(request, name, value, capacity) == ESP_OK;
}

bool authorized(httpd_req_t* request) {
    char value[128] = {};
    if (!header(request, "Authorization", value, sizeof(value))) return false;
    // Token length is fixed by provisioning. Compare every byte without early exit.
    if (token.length() != 64 || strlen(value) != 71) return false;
    const char prefix[] = "Bearer ";
    unsigned difference = 0;
    for (size_t i = 0; i < 7; ++i) difference |= value[i] ^ prefix[i];
    for (size_t i = 0; i < 64; ++i) difference |= value[i + 7] ^ token[i];
    return difference == 0;
}

bool validDigest(const char* text) {
    if (strlen(text) != 64) return false;
    for (size_t i = 0; i < 64; ++i) {
        if (!((text[i] >= '0' && text[i] <= '9') || (text[i] >= 'a' && text[i] <= 'f'))) return false;
    }
    return true;
}

bool verifyManifest(const char* version, size_t size, const char* digest, const char* encoded) {
    if (!ota_detail::newerVersion(version, FIRMWARE_VERSION) || !validDigest(digest)) return false;
    char manifest[160];
    int length = snprintf(manifest, sizeof(manifest), "tinypico\n%s\n%u\n%s\n",
                          version, static_cast<unsigned>(size), digest);
    if (length <= 0 || static_cast<size_t>(length) >= sizeof(manifest)) return false;
    unsigned char signature[80], hash[32];
    size_t signatureLength = 0;
    if (mbedtls_base64_decode(signature, sizeof(signature), &signatureLength,
                              reinterpret_cast<const unsigned char*>(encoded), strlen(encoded)) != 0) return false;
    if (mbedtls_sha256_ret(reinterpret_cast<const unsigned char*>(manifest), length, hash, 0) != 0) return false;
    mbedtls_pk_context key;
    mbedtls_pk_init(&key);
    bool valid = mbedtls_pk_parse_public_key(&key,
        reinterpret_cast<const unsigned char*>(kOtaPublicKey), strlen(kOtaPublicKey) + 1) == 0 &&
        mbedtls_pk_can_do(&key, MBEDTLS_PK_ECKEY) &&
        mbedtls_pk_ec(key)->grp.id == MBEDTLS_ECP_DP_SECP256R1 &&
        mbedtls_pk_verify(&key, MBEDTLS_MD_SHA256, hash, sizeof(hash), signature, signatureLength) == 0;
    mbedtls_pk_free(&key);
    return valid;
}

esp_err_t reject(httpd_req_t* request, const char* status, const char* message) {
    httpd_resp_set_status(request, status);
    httpd_resp_sendstr(request, message);
    return ESP_FAIL;
}

bool runningImageCanUpdate() {
    const esp_partition_t* running = esp_ota_get_running_partition();
    if (!running) return false;
    esp_ota_img_states_t state;
    esp_err_t result = esp_ota_get_state_partition(running, &state);
    if (result == ESP_ERR_NOT_FOUND || result == ESP_ERR_NOT_SUPPORTED) return true;
    return result == ESP_OK && state != ESP_OTA_IMG_PENDING_VERIFY && state != ESP_OTA_IMG_NEW;
}

esp_err_t update(httpd_req_t* request) {
    if (!authorized(request)) return reject(request, "401 Unauthorized", "Unauthorized");
    if (!takeUpdate()) return reject(request, "409 Conflict", "Update busy");
    char version[32], expected[65], signature[128];
    const esp_partition_t* partition = esp_ota_get_next_update_partition(nullptr);
    if (!partition || request->content_len <= 0 ||
        static_cast<size_t>(request->content_len) > partition->size ||
        !header(request, "X-Version", version, sizeof(version)) ||
        !header(request, "X-SHA256", expected, sizeof(expected)) ||
        !header(request, "X-Signature", signature, sizeof(signature)) ||
        !verifyManifest(version, request->content_len, expected, signature)) {
        releaseUpdate();
        return reject(request, "400 Bad Request", "Invalid manifest");
    }
    if (!ota_detail::acquireMaintenance(relay::inhibit, runningImageCanUpdate, relay::release)) {
        releaseUpdate();
        return reject(request, "409 Conflict", "Relay unavailable or image pending verification");
    }
    const uint32_t startedAt = millis();
    esp_ota_handle_t handle;
    bool started = esp_ota_begin(partition, request->content_len, &handle) == ESP_OK;
    bool ok = started;
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    ok = mbedtls_sha256_starts_ret(&sha, 0) == 0 && ok;
    int remaining = request->content_len;
    char buffer[1024];
    while (ok && remaining > 0) {
        if (static_cast<uint32_t>(millis() - startedAt) >= kMaxUploadMs) { ok = false; break; }
        int received = httpd_req_recv(request, buffer, remaining < static_cast<int>(sizeof(buffer)) ? remaining : sizeof(buffer));
        if (received <= 0 || static_cast<uint32_t>(millis() - startedAt) >= kMaxUploadMs) { ok = false; break; }
        ok = mbedtls_sha256_update_ret(&sha, reinterpret_cast<const unsigned char*>(buffer), received) == 0 &&
             esp_ota_write(handle, buffer, received) == ESP_OK;
        remaining -= received;
    }
    unsigned char digest[32] = {};
    ok = mbedtls_sha256_finish_ret(&sha, digest) == 0 && ok;
    mbedtls_sha256_free(&sha);
    char actual[65];
    for (size_t i = 0; i < sizeof(digest); ++i) snprintf(actual + i * 2, 3, "%02x", digest[i]);
    ok = ok && static_cast<uint32_t>(millis() - startedAt) < kMaxUploadMs && strcmp(actual, expected) == 0;
    if (started) {
        if (ok) ok = esp_ota_end(handle) == ESP_OK;
        else esp_ota_abort(handle);
    }
    if (ok) ok = esp_ota_set_boot_partition(partition) == ESP_OK;
    if (!ok) {
        relay::release();
        releaseUpdate();
        return reject(request, "400 Bad Request", "Firmware verification failed");
    }
    httpd_resp_sendstr(request, "Update accepted; restarting");
    delay(200);
    esp_restart();
    return ESP_OK;
}
}

namespace updater {
void begin(const DeviceConfig& config) {
    if (imageMarker[0] != 'g' || server || config.otaToken.length() != 64 ||
        !validTlsIdentity(config.tlsCert, config.tlsKey)) return;
    certificate = config.tlsCert;
    privateKey = config.tlsKey;
    token = config.otaToken;
    httpd_ssl_config_t settings = HTTPD_SSL_CONFIG_DEFAULT();
    settings.httpd.stack_size = 20480;
    settings.httpd.recv_wait_timeout = 2;
    settings.cacert_pem = reinterpret_cast<const uint8_t*>(certificate.c_str());
    settings.cacert_len = certificate.length() + 1;
    settings.prvtkey_pem = reinterpret_cast<const uint8_t*>(privateKey.c_str());
    settings.prvtkey_len = privateKey.length() + 1;
    if (httpd_ssl_start(&server, &settings) != ESP_OK) { server = nullptr; return; }
    httpd_uri_t endpoint = {};
    endpoint.uri = "/update";
    endpoint.method = HTTP_POST;
    endpoint.handler = update;
    if (httpd_register_uri_handler(server, &endpoint) != ESP_OK) {
        httpd_ssl_stop(server);
        server = nullptr;
    }
}
void poll() {}
bool healthy() { return server != nullptr; }
}
