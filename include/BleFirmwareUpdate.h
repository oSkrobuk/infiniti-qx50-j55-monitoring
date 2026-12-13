#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string>

#include <mbedtls/sha256.h>

#include "OtaImage.h"

class BleFirmwareUpdate {
public:
    uint8_t command(const uint8_t *args, size_t length, uint32_t &detail);
    void receive(const uint8_t *data, size_t length);
    void disconnect();
    void tick();

    bool busy() const { return image_size_ != 0 || reboot_pending_; }

private:
    uint8_t begin_(const uint8_t *args, size_t length);
    uint8_t flush_(const uint8_t *args, size_t length, uint32_t &detail);
    uint8_t finish_();
    void close_(bool abort);

    static constexpr size_t BATCH_CAPACITY = 4096;
    uint8_t batch_[BATCH_CAPACITY] = {};
    uint8_t expected_hash_[32] = {};
    mbedtls_sha256_context sha_ = {};
    OtaTagStream tag_;
    std::string version_;
    uint32_t image_size_ = 0;
    uint32_t received_ = 0;
    uint32_t last_activity_ = 0;
    uint32_t reboot_at_ = 0;
    size_t staged_ = 0;
    bool has_hash_ = false;
    bool invalid_ = false;
    bool disconnected_ = false;
    bool reboot_pending_ = false;
};
