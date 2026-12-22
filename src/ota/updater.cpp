#include "ota/updater.h"
#include "ota/image.h"
#include "config/device_config.h"
#include "firmware_target.h"
#include "firmware_version.h"

#include <Arduino.h>
#include <esp_https_server.h>
#include <esp_system.h>
#include <cstring>

namespace {
httpd_handle_t server = nullptr;
String certificate, privateKey, token;
const volatile char imageMarker[] = "garage-door-opener:firmware-version:" FIRMWARE_VERSION;
const volatile char targetMarker[] = "garage-door-opener:firmware-target:" FIRMWARE_TARGET;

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

esp_err_t reject(httpd_req_t* request, const char* status, const char* message) {
    httpd_resp_set_status(request, status);
    httpd_resp_sendstr(request, message);
    return ESP_FAIL;
}

int readUpload(void* context, char* buffer, size_t capacity) {
    return httpd_req_recv(static_cast<httpd_req_t*>(context), buffer, capacity);
}

esp_err_t update(httpd_req_t* request) {
    if (!authorized(request)) return reject(request, "401 Unauthorized", "Unauthorized");
    image::Manifest manifest = {};
    if (request->content_len <= 0 ||
        !header(request, "X-Version", manifest.version, sizeof(manifest.version)) ||
        !header(request, "X-SHA256", manifest.digest, sizeof(manifest.digest)) ||
        !header(request, "X-Signature", manifest.signature, sizeof(manifest.signature))) {
        return reject(request, "400 Bad Request", "Invalid manifest");
    }
    manifest.size = request->content_len;
    image::Result result = image::install(manifest, readUpload, request);
    if (result == image::Result::Invalid) {
        return reject(request, "400 Bad Request", "Invalid manifest");
    }
    if (result == image::Result::Busy) {
        return reject(request, "409 Conflict", "Relay unavailable or image pending verification");
    }
    if (result != image::Result::Accepted) {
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
    if (imageMarker[0] != 'g' || targetMarker[0] != 'g' || server || config.otaToken.length() != 64 ||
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
