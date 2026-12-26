#include "prometheus_idf/name_store.hpp"

#include "esp_err.h"
#include "esp_log.h"
#include "nvs.h"

// ESP8266 builds this file as well, see prometheus_platform_esp8266

namespace prometheus {

namespace {

const char* const kTag = "name";
// Not in the namespace of the WiFi credentials, so that forgetting the network can never take the name along
const char* const kNamespace = "lanot_name";
const char* const kKey = "name";

class NvsNameStore final : public NameStore {
 public:
  void load(char (&name)[kMaxDeviceName + 1]) override {
    name[0] = '\0';
    nvs_handle_t nvs = 0;
    esp_err_t error = nvs_open(kNamespace, NVS_READONLY, &nvs);
    if (error == ESP_OK) {
      size_t size = sizeof name;
      error = nvs_get_str(nvs, kKey, name, &size);
      if (error != ESP_OK) name[0] = '\0';
      nvs_close(nvs);
    }
    if (error != ESP_OK && error != ESP_ERR_NVS_NOT_FOUND) {
      ESP_LOGE(kTag, "cannot read the name of the device: %s", esp_err_to_name(error));
    }
  }

  bool save(const char* name) override {
    nvs_handle_t nvs = 0;
    esp_err_t error = nvs_open(kNamespace, NVS_READWRITE, &nvs);
    if (error == ESP_OK) {
      error = name[0] != '\0' ? nvs_set_str(nvs, kKey, name) : nvs_erase_key(nvs, kKey);
      if (name[0] == '\0' && error == ESP_ERR_NVS_NOT_FOUND) error = ESP_OK;
      if (error == ESP_OK) error = nvs_commit(nvs);
      nvs_close(nvs);
    }
    if (error != ESP_OK) ESP_LOGE(kTag, "cannot write: %s", esp_err_to_name(error));
    return error == ESP_OK;
  }
};

}  // namespace

void start_name(Dispatcher& dispatcher, DeviceName::OnChange on_change) {
  static NvsNameStore store;
  dispatcher.name().begin(store, on_change);
  if (dispatcher.name().get()[0] != '\0') ESP_LOGI(kTag, "this device is called %s", dispatcher.name().get());
}

}  // namespace prometheus
