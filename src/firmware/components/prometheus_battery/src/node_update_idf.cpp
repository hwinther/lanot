#include "prometheus/node_update_idf.hpp"

#include <cstring>

#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lanot/lanot_net.h"
#include "lanot/lanot_ota.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "prometheus_idf/auth_store.hpp"
#include "prometheus_ota/confirm.hpp"
#include "sdkconfig.h"

namespace prometheus {

namespace {

const char* const kTag = "node_update";
const char* const kNamespace = "lanot_node";
const char* const kConfigKey = "conf";
const char* const kRecordKey = "update";

constexpr uint32_t kPollMs = 200;
constexpr int64_t kUsPerS = 1000000;
// All of these are what an attempt may cost at most, at about 0.1 A
constexpr int64_t kJoinUs = 20 * kUsPerS;
constexpr int64_t kStartUs = 2 * kUsPerS;  // before the network task has anything to tell
constexpr int64_t kDownloadUs = 180 * kUsPerS;
constexpr int64_t kInstallUs = kDownloadUs + 60 * kUsPerS;  // with checking what was downloaded

void wait() {
  if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();
  vTaskDelay(pdMS_TO_TICKS(kPollMs));
}

template <typename Change>
bool save(Change change) {
  nvs_handle_t nvs = 0;
  esp_err_t error = nvs_open(kNamespace, NVS_READWRITE, &nvs);
  if (error == ESP_OK) {
    error = change(nvs);
    if (error == ESP_OK) error = nvs_commit(nvs);
    nvs_close(nvs);
  }
  if (error != ESP_OK) ESP_LOGE(kTag, "cannot write to NVS: %s", esp_err_to_name(error));
  return error == ESP_OK;
}

const char* describe(lanot_net_error_t error) {
  switch (error) {
    case LANOT_NET_ERROR_NOT_FOUND: return "the WiFi network was not found";
    case LANOT_NET_ERROR_AUTH: return "the WiFi network refuses the password";
    case LANOT_NET_ERROR_NONE:
    case LANOT_NET_ERROR_TIMEOUT:
    case LANOT_NET_ERROR_OTHER: break;
  }
  return "cannot join the WiFi network";
}

}  // namespace

esp_err_t start_node_storage() {
  esp_err_t error = nvs_flash_init();
  if (error == ESP_ERR_NVS_NO_FREE_PAGES || error == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    if (image_on_trial()) go_back_to_previous_image();
    ESP_LOGE(kTag, "erasing NVS (%s): the key and the WiFi network have to be written again", esp_err_to_name(error));
    error = nvs_flash_erase();
    if (error == ESP_OK) error = nvs_flash_init();
  }
  return error;
}

void load_stored_config(char* text, size_t size) {
  text[0] = '\0';
  nvs_handle_t nvs = 0;
  esp_err_t error = start_node_storage();
  if (error == ESP_OK) error = nvs_open(kNamespace, NVS_READONLY, &nvs);
  if (error == ESP_OK) {
    error = nvs_get_str(nvs, kConfigKey, text, &size);
    nvs_close(nvs);
  }
  if (error == ESP_OK) return;
  text[0] = '\0';
  if (error != ESP_ERR_NVS_NOT_FOUND) ESP_LOGE(kTag, "cannot read the configuration: %s", esp_err_to_name(error));
}

bool image_on_trial() { return ota::image_is_new(); }

void go_back_to_previous_image() {
  const esp_err_t error = esp_ota_mark_app_invalid_rollback_and_reboot();
  ESP_LOGE(kTag, "cannot go back: %s", esp_err_to_name(error));
}

bool IdfUpdateHal::checks_signatures() { return sizeof(CONFIG_LANOT_OTA_PUBLIC_KEYS) > 1; }

bool IdfUpdateHal::load_key(uint8_t (&key)[kDeviceKeySize]) { return load_device_key(key); }

void IdfUpdateHal::load_record(UpdateRecord* record) {
  *record = {};
  nvs_handle_t nvs = 0;
  if (nvs_open(kNamespace, NVS_READONLY, &nvs) != ESP_OK) return;
  size_t size = sizeof *record;
  if (nvs_get_blob(nvs, kRecordKey, record, &size) != ESP_OK || size != sizeof *record) *record = {};
  nvs_close(nvs);
}

bool IdfUpdateHal::save_record(const UpdateRecord& record) {
  return save([&record](nvs_handle_t nvs) { return nvs_set_blob(nvs, kRecordKey, &record, sizeof record); });
}

bool IdfUpdateHal::confirm() {
  const esp_err_t error = esp_ota_mark_app_valid_cancel_rollback();
  if (error != ESP_OK) ESP_LOGE(kTag, "cannot confirm the image: %s", esp_err_to_name(error));
  return error == ESP_OK;
}

const char* IdfUpdateHal::join_network() {
  // Before the radio is used for anything else: the next image may have no configuration
  if (config_ != nullptr && !save([this](nvs_handle_t nvs) { return nvs_set_str(nvs, kConfigKey, config_); })) {
    return "the configuration cannot be stored";
  }
  radio_.radio_stop();
  lanot_net_config_t config = {};
  config.device_name = "room-sensor";
  config.station_only = true;
  const lanot_err_t error = lanot_net_start(&config);
  if (error != LANOT_OK) {
    ESP_LOGE(kTag, "lanot_net_start: %s", esp_err_to_name(error));
    return "WiFi does not start";
  }
  const int64_t start = esp_timer_get_time();
  lanot_net_status_t status = {};
  while (true) {
    wait();
    lanot_net_get_status(&status);
    if (status.mode == LANOT_NET_CONNECTED) return nullptr;
    const int64_t passed = esp_timer_get_time() - start;
    if (status.mode == LANOT_NET_OFF && passed > kStartUs) return "no WiFi network is stored";
    if (passed > kJoinUs) return describe(status.error);
  }
}

const char* IdfUpdateHal::install(const char* url) {
  if (lanot_ota_set_source(url) != LANOT_OK) return "the url cannot be used";
  const lanot_ota_start_t started = lanot_ota_start();
  if (started != LANOT_OTA_STARTED) {
    ESP_LOGE(kTag, "lanot_ota_start: %d", started);
    return "the update does not start";
  }
  const int64_t start = esp_timer_get_time();
  static lanot_ota_status_t status;  // the reason is in it
  while (true) {
    wait();
    lanot_ota_get_status(&status);  // when it has worked, the chip restarts from the task of the update
    if (status.state == LANOT_OTA_IDLE) return status.error;
    const int64_t passed = esp_timer_get_time() - start;
    const bool downloading = status.state == LANOT_OTA_CONNECTING || status.state == LANOT_OTA_DOWNLOADING;
    // The slot to start from is changed at the very end, so going to sleep in between leaves everything as it was
    if (passed > (downloading ? kDownloadUs : kInstallUs)) return "it took too long";
  }
}

}  // namespace prometheus
