#include "ota/image.h"
#include "ota/maintenance.h"
#include "control/relay_controller.h"
#include "firmware_version.h"
#include "ota_public_key.h"

#include <Arduino.h>
#include <esp_ota_ops.h>
#include <mbedtls/base64.h>
#include <mbedtls/pk.h>
#include <mbedtls/sha256.h>
#include <cstdio>
#include <cstring>

namespace {
portMUX_TYPE updateMux = portMUX_INITIALIZER_UNLOCKED;
bool updating = false;
constexpr uint32_t kMaxUploadMs = 120000;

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

bool runningImageCanUpdate() {
    const esp_partition_t* running = esp_ota_get_running_partition();
    if (!running) return false;
    esp_ota_img_states_t state;
    esp_err_t result = esp_ota_get_state_partition(running, &state);
    if (result == ESP_ERR_NOT_FOUND || result == ESP_ERR_NOT_SUPPORTED) return true;
    return result == ESP_OK && state != ESP_OTA_IMG_PENDING_VERIFY && state != ESP_OTA_IMG_NEW;
}
}

namespace image {
bool valid(const Manifest& input) {
    if (!wellFormed(input)) return false;
    char manifest[160] = {};
    int length = snprintf(manifest, sizeof(manifest), "tinypico\n%s\n%u\n%s\n",
                          input.version, static_cast<unsigned>(input.size), input.digest);
    if (length <= 0 || static_cast<size_t>(length) >= sizeof(manifest) ||
        input.size != static_cast<unsigned>(input.size)) return false;
    unsigned char signature[80] = {}, hash[32] = {};
    size_t signatureLength = 0;
    if (mbedtls_base64_decode(signature, sizeof(signature), &signatureLength,
                              reinterpret_cast<const unsigned char*>(input.signature),
                              strlen(input.signature)) != 0) return false;
    if (mbedtls_sha256_ret(reinterpret_cast<const unsigned char*>(manifest), length, hash, 0) != 0) return false;
    mbedtls_pk_context key;
    mbedtls_pk_init(&key);
    bool verified = mbedtls_pk_parse_public_key(&key,
        reinterpret_cast<const unsigned char*>(kOtaPublicKey), strlen(kOtaPublicKey) + 1) == 0 &&
        mbedtls_pk_can_do(&key, MBEDTLS_PK_ECKEY) &&
        mbedtls_pk_ec(key)->grp.id == MBEDTLS_ECP_DP_SECP256R1 &&
        mbedtls_pk_verify(&key, MBEDTLS_MD_SHA256, hash, sizeof(hash), signature, signatureLength) == 0;
    mbedtls_pk_free(&key);
    return verified;
}

Result install(const Manifest& manifest, Reader reader, void* context) {
    if (!reader || !wellFormedAndNewer(manifest, FIRMWARE_VERSION) || !valid(manifest)) return Result::Invalid;
    if (!takeUpdate()) return Result::Busy;
    const esp_partition_t* partition = esp_ota_get_next_update_partition(nullptr);
    if (!partition || manifest.size > partition->size) {
        releaseUpdate();
        return Result::Invalid;
    }
    if (!ota_detail::acquireMaintenance(relay::inhibit, runningImageCanUpdate, relay::release)) {
        releaseUpdate();
        return Result::Busy;
    }
    const uint32_t startedAt = millis();
    esp_ota_handle_t handle = {};
    bool started = esp_ota_begin(partition, manifest.size, &handle) == ESP_OK;
    bool ok = started;
    mbedtls_sha256_context sha;
    mbedtls_sha256_init(&sha);
    ok = mbedtls_sha256_starts_ret(&sha, 0) == 0 && ok;
    size_t remaining = manifest.size;
    char buffer[1024] = {};
    while (ok && remaining > 0) {
        if (static_cast<uint32_t>(millis() - startedAt) >= kMaxUploadMs) { ok = false; break; }
        size_t capacity = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
        int received = reader(context, buffer, capacity);
        if (received <= 0 || static_cast<size_t>(received) > capacity ||
            static_cast<uint32_t>(millis() - startedAt) >= kMaxUploadMs) { ok = false; break; }
        ok = mbedtls_sha256_update_ret(&sha, reinterpret_cast<const unsigned char*>(buffer), received) == 0 &&
             esp_ota_write(handle, buffer, received) == ESP_OK;
        remaining -= static_cast<size_t>(received);
    }
    unsigned char digest[32] = {};
    ok = mbedtls_sha256_finish_ret(&sha, digest) == 0 && ok;
    mbedtls_sha256_free(&sha);
    char actual[65] = {};
    for (size_t i = 0; i < sizeof(digest); ++i) snprintf(actual + i * 2, 3, "%02x", digest[i]);
    ok = ok && static_cast<uint32_t>(millis() - startedAt) < kMaxUploadMs &&
         strcmp(actual, manifest.digest) == 0;
    if (started) {
        if (ok) ok = esp_ota_end(handle) == ESP_OK;
        else esp_ota_abort(handle);
    }
    if (ok) ok = esp_ota_set_boot_partition(partition) == ESP_OK;
    if (!ok) {
        relay::release();
        releaseUpdate();
        return Result::Failed;
    }
    return Result::Accepted;
}
}
