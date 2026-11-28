#include "totp_store.h"

#include "esp_log.h"
#include "nvs.h"

#include <cstring>

namespace {

constexpr const char *kTag = "totp_store";
constexpr const char *kNamespace = "totp";
constexpr const char *kBlobKey = "accounts";
constexpr uint32_t kMagic = 0x544f5450;  // "PTOT"
constexpr uint16_t kVersion = 1;

struct StoreBlob {
    uint32_t magic;
    uint16_t version;
    uint16_t count;
    totp_account_t items[TOTP_MAX_ACCOUNTS];
};

bool valid_account(const totp_account_t &a) {
    return a.secret_len > 0 && a.secret_len <= TOTP_SECRET_MAX &&
           (a.digits == 6 || a.digits == 8) && a.period >= 15 && a.period <= 120 &&
           a.label[0] != 0;
}

size_t load_blob(StoreBlob *blob) {
    if (!blob) return 0;
    std::memset(blob, 0, sizeof(*blob));
    blob->magic = kMagic;
    blob->version = kVersion;
    nvs_handle_t handle;
    if (nvs_open(kNamespace, NVS_READONLY, &handle) != ESP_OK) return 0;
    size_t size = sizeof(*blob);
    const esp_err_t err = nvs_get_blob(handle, kBlobKey, blob, &size);
    nvs_close(handle);
    if (err != ESP_OK || size != sizeof(*blob) || blob->magic != kMagic ||
        blob->version != kVersion || blob->count > TOTP_MAX_ACCOUNTS) {
        std::memset(blob, 0, sizeof(*blob));
        blob->magic = kMagic;
        blob->version = kVersion;
        return 0;
    }
    return blob->count;
}

esp_err_t save_blob(const StoreBlob &blob) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open(kNamespace, NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(handle, kBlobKey, &blob, sizeof(blob));
    if (err == ESP_OK) err = nvs_commit(handle);
    nvs_close(handle);
    return err;
}

}  // namespace

extern "C" size_t totp_store_load(totp_account_t *out, size_t max) {
    if (!out || !max) return 0;
    StoreBlob blob;
    const size_t count = load_blob(&blob);
    size_t n = 0;
    for (size_t i = 0; i < count && n < max; ++i) {
        if (!valid_account(blob.items[i])) continue;
        blob.items[i].label[TOTP_LABEL_MAX - 1] = 0;
        out[n++] = blob.items[i];
    }
    return n;
}

extern "C" totp_store_result_t totp_store_add(const char *text) {
    if (!text || !text[0]) return TOTP_STORE_INVALID;
    StoreBlob blob;
    size_t count = load_blob(&blob);
    if (count >= TOTP_MAX_ACCOUNTS) return TOTP_STORE_FULL;

    totp_account_t item{};
    size_t secret_len = 0;
    if (!totp_uri_parse(text, item.label, sizeof(item.label), item.secret, sizeof(item.secret),
                        &secret_len, &item.digits, &item.period)) {
        return TOTP_STORE_INVALID;
    }
    item.secret_len = static_cast<uint8_t>(secret_len);
    if (!valid_account(item)) return TOTP_STORE_INVALID;
    for (size_t i = 0; i < count; ++i) {
        if (blob.items[i].secret_len == item.secret_len &&
            std::memcmp(blob.items[i].secret, item.secret, item.secret_len) == 0) {
            return TOTP_STORE_DUPLICATE;
        }
    }
    blob.items[count++] = item;
    blob.count = static_cast<uint16_t>(count);
    if (save_blob(blob) != ESP_OK) {
        ESP_LOGE(kTag, "Failed to save account");
        return TOTP_STORE_IO;
    }
    ESP_LOGI(kTag, "Account added (%u total)", static_cast<unsigned>(count));
    return TOTP_STORE_OK;
}

extern "C" totp_store_result_t totp_store_remove(size_t index) {
    StoreBlob blob;
    const size_t count = load_blob(&blob);
    if (index >= count) return TOTP_STORE_INVALID;
    for (size_t i = index; i + 1 < count; ++i) blob.items[i] = blob.items[i + 1];
    std::memset(&blob.items[count - 1], 0, sizeof(blob.items[0]));
    blob.count = static_cast<uint16_t>(count - 1);
    if (save_blob(blob) != ESP_OK) return TOTP_STORE_IO;
    ESP_LOGI(kTag, "Account removed (%u left)", static_cast<unsigned>(count - 1));
    return TOTP_STORE_OK;
}
