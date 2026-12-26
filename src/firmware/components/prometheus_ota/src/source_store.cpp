// The address of updates in NVS, on all chips.
#include "esp_err.h"
#include "esp_log.h"
#include "nvs.h"
#include "prometheus_ota/update_source.hpp"

namespace prometheus::ota {

namespace {

const char* const kTag = "ota";
const char* const kNamespace = "lanot_ota";  // on ESP8266 the record of a trial is in it too
const char* const kKey = "url";

class NvsSourceStore final : public SourceStore {
 public:
  void load(char (&url)[kMaxSourceUrl]) override {
    nvs_handle_t nvs = 0;
    esp_err_t error = nvs_open(kNamespace, NVS_READONLY, &nvs);
    if (error == ESP_OK) {
      size_t size = sizeof url;
      error = nvs_get_str(nvs, kKey, url, &size);
      nvs_close(nvs);
    }
    if (error == ESP_OK) return;
    url[0] = '\0';
    if (error != ESP_ERR_NVS_NOT_FOUND) ESP_LOGE(kTag, "cannot read the stored address: %s", esp_err_to_name(error));
  }

  bool save(const char* url) override {
    nvs_handle_t nvs = 0;
    esp_err_t error = nvs_open(kNamespace, NVS_READWRITE, &nvs);
    if (error == ESP_OK) {
      error = url[0] != '\0' ? nvs_set_str(nvs, kKey, url) : nvs_erase_key(nvs, kKey);
      if (url[0] == '\0' && error == ESP_ERR_NVS_NOT_FOUND) error = ESP_OK;
      if (error == ESP_OK) error = nvs_commit(nvs);
      nvs_close(nvs);
    }
    if (error != ESP_OK) ESP_LOGE(kTag, "cannot store the address: %s", esp_err_to_name(error));
    return error == ESP_OK;
  }
};

}  // namespace

SourceStore& nvs_source_store() {
  static NvsSourceStore store;
  return store;
}

}  // namespace prometheus::ota
