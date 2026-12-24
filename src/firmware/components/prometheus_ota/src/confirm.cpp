#include "prometheus_ota/confirm.hpp"

#include "esp_err.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "prometheus_ota/image_check.hpp"

namespace prometheus::ota {

namespace {
constexpr char kTag[] = "ota";
}

bool image_is_new() {
  esp_ota_img_states_t state = ESP_OTA_IMG_UNDEFINED;
  return esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
         state == ESP_OTA_IMG_PENDING_VERIFY;
}

void confirm_when_working(const NetworkServer& server) {
  ESP_LOGW(kTag, "new image: the previous one comes back at the next reset, unless this one gets a network first");
  ImageCheck check;
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(1000));
    lanot_net_status_t status;
    if (lanot_net_get_status(&status) != LANOT_OK) continue;  // the network never started
    const char* reason =
        check.update(status, server.started(), static_cast<uint32_t>(esp_timer_get_time() / 1000000));
    if (reason == nullptr) continue;
    const esp_err_t error = esp_ota_mark_app_valid_cancel_rollback();
    if (error == ESP_OK) {
      ESP_LOGI(kTag, "new image confirmed: %s", reason);
      return;
    }
    ESP_LOGE(kTag, "cannot confirm the new image: %s", esp_err_to_name(error));
  }
}

}  // namespace prometheus::ota
