#include "prometheus_idf/auth_store.hpp"

#include <cstdio>
#include <cstring>

#include "esp_err.h"
#include "esp_log.h"
#include "nvs.h"
#include "sdkconfig.h"

// ESP8266 builds this file as well, see prometheus_platform_esp8266
#if CONFIG_IDF_TARGET_ESP8266
#include "esp_system.h"
#else
#include "esp_mac.h"
#endif

namespace prometheus {

namespace {

const char* const kTag = "auth";
const char* const kNamespace = "lanot_auth";
const char* const kKey = "key";
const char* const kCounter = "counter";

class NvsAuthStore final : public AuthStore {
 public:
  bool load(AuthRecord* record) override {
    *record = {};
    nvs_handle_t nvs = 0;
    esp_err_t error = nvs_open(kNamespace, NVS_READONLY, &nvs);
    if (error == ESP_ERR_NVS_NOT_FOUND) return true;  // nothing has been stored yet
    if (error == ESP_OK) {
      size_t size = sizeof record->key;
      error = nvs_get_blob(nvs, kKey, record->key, &size);
      record->has_key = error == ESP_OK && size == sizeof record->key;
      if (error == ESP_OK && !record->has_key) error = ESP_ERR_NVS_INVALID_LENGTH;
      if (error == ESP_ERR_NVS_NOT_FOUND) error = ESP_OK;
    }
    if (error == ESP_OK) {
      error = nvs_get_u32(nvs, kCounter, &record->counter);
      if (error == ESP_ERR_NVS_NOT_FOUND) error = ESP_OK;
    }
    if (nvs != 0) nvs_close(nvs);
    if (error != ESP_OK) ESP_LOGE(kTag, "cannot read the device key: %s", esp_err_to_name(error));
    return error == ESP_OK;
  }

  bool save_key(const uint8_t* key) override {
    return save([key](nvs_handle_t nvs) {
      if (key != nullptr) return nvs_set_blob(nvs, kKey, key, kDeviceKeySize);
      const esp_err_t error = nvs_erase_key(nvs, kKey);
      return error == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : error;
    });
  }

  bool save_counter(uint32_t counter) override {
    return save([counter](nvs_handle_t nvs) { return nvs_set_u32(nvs, kCounter, counter); });
  }

 private:
  template <typename Change>
  static bool save(Change change) {
    nvs_handle_t nvs = 0;
    esp_err_t error = nvs_open(kNamespace, NVS_READWRITE, &nvs);
    if (error == ESP_OK) {
      error = change(nvs);
      if (error == ESP_OK) error = nvs_commit(nvs);
      nvs_close(nvs);
    }
    if (error != ESP_OK) ESP_LOGE(kTag, "cannot write: %s", esp_err_to_name(error));
    return error == ESP_OK;
  }
};

}  // namespace

void start_auth(Dispatcher& dispatcher, const DeviceConfig& config) {
  bool allow_unsigned = false;
  const char* option = config.get("allow_unsigned");
  if (option != nullptr && !parse_bool(option, &allow_unsigned)) {
    allow_unsigned = false;
    ESP_LOGE(kTag, "allow_unsigned is neither true nor false, taking it as false");
  }
  uint8_t mac[6] = {};
  ESP_ERROR_CHECK_WITHOUT_ABORT(esp_read_mac(mac, ESP_MAC_WIFI_STA));
  char id[13];
  snprintf(id, sizeof id, "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);

  static NvsAuthStore store;
  dispatcher.auth().begin(store, id, allow_unsigned);
  if (dispatcher.auth().has_key()) {
    ESP_LOGI(kTag, "device %s has a key", id);
  } else if (allow_unsigned) {
    ESP_LOGE(kTag, "device %s is OPEN: no key, and allow_unsigned is on. Anyone on the network can reset, update and "
             "reconfigure it. Set a key with: key <64 hex digits>", id);
  } else {
    ESP_LOGW(kTag, "device %s has no key: reset, updates and such only work here. Set one with: key <64 hex digits>", id);
  }
}

bool load_device_key(uint8_t (&key)[kDeviceKeySize]) {
  NvsAuthStore store;
  AuthRecord record;
  if (!store.load(&record) || !record.has_key) return false;
  memcpy(key, record.key, sizeof key);
  return true;
}

}  // namespace prometheus
