#include "BleFirmwareUpdate.h"

#include <string.h>

#include <Arduino.h>
#include <Update.h>
#include <esp_system.h>

#include "BuildInfo.h"
#include "BleProtocol.h"

uint8_t BleFirmwareUpdate::command(const uint8_t *args, size_t length, uint32_t &detail)
{
    if (length == 0) return RESULT_BAD_ARGS;
    if (reboot_pending_) return RESULT_BUSY;
    switch (args[0]) {
        case 1: return begin_(args + 1, length - 1);
        case 2: return flush_(args + 1, length - 1, detail);
        case 3: return length == 1 ? finish_() : RESULT_BAD_ARGS;
        case 4:
            if (length != 1) return RESULT_BAD_ARGS;
            close_(true);
            return RESULT_OK;
        default: return RESULT_BAD_ARGS;
    }
}

uint8_t BleFirmwareUpdate::begin_(const uint8_t *args, size_t length)
{
    if (busy() || Update.isRunning()) return RESULT_BUSY;
    if (length <= 4 || length > 18) return RESULT_BAD_ARGS;
    uint32_t size = 0;
    memcpy(&size, args, sizeof(size));
    if (size < OTA_IMAGE_HEADER_LEN || size > 0xFFFFFFu) return RESULT_BAD_ARGS;
    for (size_t i = 4; i < length; ++i) {
        if ((args[i] < '0' || args[i] > '9') && args[i] != '.') return RESULT_BAD_ARGS;
    }
    if (!Update.begin(size)) return RESULT_BUSY;
    mbedtls_sha256_init(&sha_);
    if (mbedtls_sha256_starts_ret(&sha_, 0) != 0) {
        mbedtls_sha256_free(&sha_);
        Update.abort();
        return RESULT_BUSY;
    }
    tag_.reset();
    version_.assign(reinterpret_cast<const char *>(args + 4), length - 4);
    image_size_ = size;
    last_activity_ = millis();
    return RESULT_OK;
}

void BleFirmwareUpdate::receive(const uint8_t *data, size_t length)
{
    if (image_size_ == 0 || invalid_ || disconnected_) return;
    if (length <= 4) {
        invalid_ = true;
        return;
    }
    uint32_t offset = 0;
    memcpy(&offset, data, sizeof(offset));
    const size_t count = length - 4;
    if (!has_hash_ && offset == UINT32_MAX && count == sizeof(expected_hash_)) {
        memcpy(expected_hash_, data + 4, count);
        has_hash_ = true;
    } else if (has_hash_ && offset == received_ + staged_ &&
               count <= image_size_ - offset && count <= sizeof(batch_) - staged_) {
        memcpy(batch_ + staged_, data + 4, count);
        staged_ += count;
    } else {
        invalid_ = true;
        return;
    }
    last_activity_ = millis();
}

uint8_t BleFirmwareUpdate::flush_(const uint8_t *args, size_t length, uint32_t &detail)
{
    if (image_size_ == 0 || length != 4) return RESULT_BAD_ARGS;
    uint32_t end = 0;
    memcpy(&end, args, sizeof(end));
    if (invalid_ || !has_hash_ || staged_ == 0 || end != received_ + staged_) {
        close_(true);
        return RESULT_BAD_ARGS;
    }
    tag_.feed(batch_, staged_);
    if (tag_.found()) {
        const char *production_env = ota_ble_production_env(BUILD_ENV);
        const OtaTag &tag = tag_.tag();
        const bool compatible = tag.env == BUILD_ENV || (production_env != nullptr && tag.env == production_env);
        if (!compatible || tag.version != version_.c_str()) {
            close_(true);
            return RESULT_BAD_ARGS;
        }
    }
    if (mbedtls_sha256_update_ret(&sha_, batch_, staged_) != 0 || Update.write(batch_, staged_) != staged_) {
        close_(true);
        return RESULT_BUSY;
    }
    received_ = end;
    staged_ = 0;
    detail = received_ << 8;
    last_activity_ = millis();
    return RESULT_OK;
}

uint8_t BleFirmwareUpdate::finish_()
{
    if (image_size_ == 0) return RESULT_BAD_ARGS;
    uint8_t hash[sizeof(expected_hash_)] = {};
    if (invalid_ || received_ != image_size_ || staged_ != 0 || !tag_.found() ||
        mbedtls_sha256_finish_ret(&sha_, hash) != 0 || memcmp(hash, expected_hash_, sizeof(hash)) != 0) {
        close_(true);
        return RESULT_BAD_ARGS;
    }
    if (!Update.end()) {
        close_(true);
        return RESULT_BUSY;
    }
    close_(false);
    reboot_pending_ = true;
    reboot_at_ = millis() + 750;
    return RESULT_OK;
}

void BleFirmwareUpdate::close_(bool abort)
{
    if (image_size_ == 0) return;
    if (abort && Update.isRunning()) Update.abort();
    mbedtls_sha256_free(&sha_);
    image_size_ = 0;
    received_ = 0;
    staged_ = 0;
    has_hash_ = false;
    invalid_ = false;
    disconnected_ = false;
}

void BleFirmwareUpdate::disconnect()
{
    if (image_size_ != 0) disconnected_ = true;
}

void BleFirmwareUpdate::tick()
{
    const uint32_t now = millis();
    if (image_size_ != 0 && (disconnected_ || now - last_activity_ >= 30000)) close_(true);
    if (reboot_pending_ && static_cast<int32_t>(now - reboot_at_) >= 0) {
        reboot_pending_ = false;
        ESP.restart();
    }
}
