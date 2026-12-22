#include "ota/releases.h"
#include "ota/github.h"
#include "ota/image.h"
#include "ota/target.h"
#include "control/relay_controller.h"
#include "firmware_target.h"
#include "firmware_version.h"

#include <Arduino.h>
#include <WiFi.h>
#include <cJSON.h>
#include <esp_http_client.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <strings.h>

// Arduino's WiFiClientSecure header shadows the SDK header with the same name.
extern "C" esp_err_t esp_crt_bundle_attach(void* conf);

namespace {
constexpr uint32_t kCheckMs = 6UL * 60 * 60 * 1000;
constexpr uint32_t kRetryMs = 5UL * 60 * 1000;
constexpr size_t kUrlSize = 2048;
constexpr size_t kManifestSize = 2048;
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
TaskHandle_t worker = nullptr;
image::Manifest advertised{};
releases::Status current = {FIRMWARE_VERSION, false};
bool checking = false;

void logFailure(github::Diagnostic code) {
    const char* text = github::diagnostic(code);
    // One UART-locked write, with a leading newline, keeps provisioning JSON intact.
    Serial.write(reinterpret_cast<const uint8_t*>(text), std::strlen(text));
}

bool online() {
    return WiFi.status() == WL_CONNECTED && time(nullptr) >= 1704067200;
}

struct Redirect {
    char url[kUrlSize]{};
    bool invalid = false;
};
Redirect redirect;

esp_err_t onHttpEvent(esp_http_client_event_t* event) {
    if (event->event_id != HTTP_EVENT_ON_HEADER || !event->header_key ||
        strcasecmp(event->header_key, "Location") != 0) return ESP_OK;
    auto* redirect = static_cast<Redirect*>(event->user_data);
    if (!event->header_value || redirect->url[0] ||
        std::strlen(event->header_value) >= sizeof(redirect->url)) {
        redirect->invalid = true;
    } else {
        std::strcpy(redirect->url, event->header_value);
    }
    return ESP_OK;
}

esp_http_client_handle_t openUrl(const char* initial, int& length) {
    char url[kUrlSize];
    if (std::strlen(initial) >= sizeof(url)) return nullptr;
    std::strcpy(url, initial);
    for (unsigned hop = 0; hop < 5; ++hop) {
        if (!github::allowedUrl(url)) return nullptr;
        redirect = {};
        esp_http_client_config_t config{};
        config.url = url;
        // GitHub's signed CDN redirect exceeds the SDK's 512-byte default.
        config.buffer_size_tx = kUrlSize + 256;
        config.buffer_size = kUrlSize + 256;
        config.timeout_ms = 8000;
        config.disable_auto_redirect = true;
        config.crt_bundle_attach = esp_crt_bundle_attach;
        config.event_handler = onHttpEvent;
        config.user_data = &redirect;
        esp_http_client_handle_t client = esp_http_client_init(&config);
        if (!client) return nullptr;
        if (esp_http_client_open(client, 0) != ESP_OK) {
            esp_http_client_cleanup(client);
            return nullptr;
        }
        length = esp_http_client_fetch_headers(client);
        const int status = esp_http_client_get_status_code(client);
        if (status == 200 && !redirect.invalid) return client;
        const bool follows = (status == 301 || status == 302 || status == 303 ||
                              status == 307 || status == 308) &&
                             !redirect.invalid && github::allowedUrl(redirect.url);
        if (follows) std::strcpy(url, redirect.url);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        if (!follows) return nullptr;
    }
    return nullptr;
}

const cJSON* uniqueField(const cJSON* object, const char* name) {
    const cJSON* found = nullptr;
    for (const cJSON* item = object->child; item; item = item->next) {
        if (item->string && std::strcmp(item->string, name) == 0) {
            if (found) return nullptr;
            found = item;
        }
    }
    return found;
}

bool copyField(const cJSON* object, const char* name, char* out, size_t capacity) {
    const cJSON* item = uniqueField(object, name);
    if (!cJSON_IsString(item) || !item->valuestring ||
        std::strlen(item->valuestring) >= capacity) return false;
    std::strcpy(out, item->valuestring);
    return true;
}

bool parseManifest(const char* text, size_t length, image::Manifest& manifest) {
    if (!github::boundedJsonDepth(text)) return false;
    const char* end = nullptr;
    cJSON* root = cJSON_ParseWithLengthOpts(text, length + 1, &end, true);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return false;
    }
    char target[ota_detail::kMaxTargetLength + 1]{};
    const cJSON* size = uniqueField(root, "size");
    const bool validSize = cJSON_IsNumber(size) && std::isfinite(size->valuedouble) &&
        size->valuedouble > 0 && size->valuedouble <= github::kMaxImageSize &&
        std::floor(size->valuedouble) == size->valuedouble;
    if (validSize) manifest.size = static_cast<size_t>(size->valuedouble);
    const bool valid = validSize && copyField(root, "target", target, sizeof(target)) &&
        github::validTargetAndSize(target, FIRMWARE_TARGET, manifest.size) &&
        copyField(root, "version", manifest.version, sizeof(manifest.version)) &&
        copyField(root, "sha256", manifest.digest, sizeof(manifest.digest)) &&
        copyField(root, "signature", manifest.signature, sizeof(manifest.signature)) &&
        image::valid(manifest);
    cJSON_Delete(root);
    return valid;
}

bool checkRelease() {
    const uint32_t started = millis();
    // Static, not on the stack: this frame is live through the whole check on the 16 KB worker.
    // The longest manifest URL is 128 characters.
    static char url[160];
    if (!github::manifestUrl(FIRMWARE_TARGET, url, sizeof(url))) {
        logFailure(github::Diagnostic::ManifestDownload);
        return false;
    }
    int length = 0;
    esp_http_client_handle_t client = openUrl(url, length);
    if (!client) {
        logFailure(github::Diagnostic::ManifestDownload);
        return false;
    }
    char text[kManifestSize + 1]{};
    size_t used = 0;
    bool ok = length <= static_cast<int>(kManifestSize);
    while (ok && used < kManifestSize) {
        if (millis() - started >= 60000) { ok = false; break; }
        const int n = esp_http_client_read(client, text + used, kManifestSize - used);
        if (n < 0) { ok = false; break; }
        if (n == 0) break;
        used += static_cast<size_t>(n);
    }
    ok = ok && millis() - started < 60000 && used < kManifestSize &&
         esp_http_client_is_complete_data_received(client) &&
         std::memchr(text, '\0', used) == nullptr;
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    image::Manifest manifest{};
    if (!ok || !parseManifest(text, used, manifest)) {
        logFailure(github::Diagnostic::ManifestInvalid);
        return false;
    }
    portENTER_CRITICAL(&mux);
    github::setCandidate(manifest, FIRMWARE_VERSION, advertised, current.latest);
    portEXIT_CRITICAL(&mux);
    return true;
}

int readImage(void* context, char* buffer, size_t length) {
    return esp_http_client_read(static_cast<esp_http_client_handle_t>(context), buffer, length);
}

void installRelease(const image::Manifest& manifest) {
    char url[256];
    if (!github::imageUrl(FIRMWARE_TARGET, manifest.version, url, sizeof(url))) {
        logFailure(github::Diagnostic::InstallerInvalid);
        return;
    }
    int length = 0;
    esp_http_client_handle_t client = openUrl(url, length);
    if (!client) {
        logFailure(github::Diagnostic::ImageDownload);
        return;
    }
    const image::Result result = length > 0 && static_cast<size_t>(length) == manifest.size
        ? image::install(manifest, readImage, client) : image::Result::Failed;
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (result == image::Result::Accepted) esp_restart();
    else if (length <= 0 || static_cast<size_t>(length) != manifest.size)
        logFailure(github::Diagnostic::ImageLength);
    else if (result == image::Result::Invalid) logFailure(github::Diagnostic::InstallerInvalid);
    else if (result == image::Result::Busy) logFailure(github::Diagnostic::InstallerBusy);
    else logFailure(github::Diagnostic::InstallerFailed);
}

void run(void*) {
    uint32_t lastCheck = 0;
    uint32_t interval = 0;
    for (;;) {
        uint32_t notification = 0;
        xTaskNotifyWait(0, UINT32_MAX, &notification, pdMS_TO_TICKS(1000));
        if (notification) {
            image::Manifest manifest{};
            portENTER_CRITICAL(&mux);
            manifest = advertised;
            portEXIT_CRITICAL(&mux);
            if (online()) installRelease(manifest);
            else logFailure(github::Diagnostic::Offline);
            portENTER_CRITICAL(&mux);
            current.installing = false;
            portEXIT_CRITICAL(&mux);
        }
        const uint32_t now = millis();
        bool due = online() && (interval == 0 || now - lastCheck >= interval);
        portENTER_CRITICAL(&mux);
        due = due && !current.installing;
        if (due) checking = true;
        portEXIT_CRITICAL(&mux);
        if (due) {
            const bool ok = checkRelease();
            lastCheck = millis();
            interval = ok ? kCheckMs : kRetryMs;
            portENTER_CRITICAL(&mux);
            checking = false;
            portEXIT_CRITICAL(&mux);
        }
    }
}
}

namespace releases {
void begin() {
    if (worker) return;
    if (xTaskCreate(run, "release-check", 16384, nullptr, 1, &worker) != pdPASS)
        logFailure(github::Diagnostic::WorkerFailed);
}

bool requestInstall(const char* version) {
    if (!version || !worker || !online() || !relay::ready() || !relay::inhibit()) return false;
    relay::release();
    portENTER_CRITICAL(&mux);
    const bool accepted = !current.installing && !checking && advertised.size != 0 &&
                          matchesCandidate(version, advertised.version);
    if (accepted) current.installing = true;
    portEXIT_CRITICAL(&mux);
    if (accepted) xTaskNotify(worker, 1, eSetBits);
    return accepted;
}

Status status() {
    portENTER_CRITICAL(&mux);
    Status result = current;
    portEXIT_CRITICAL(&mux);
    return result;
}
}
