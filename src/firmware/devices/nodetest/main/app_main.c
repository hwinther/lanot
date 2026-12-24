#include <inttypes.h>

#include "esp_app_desc.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "sdkconfig.h"

static const char *TAG = "lanot";

static void log_partition(const esp_partition_t *partition)
{
    ESP_LOGI(TAG, "partition %s at 0x%" PRIx32 ", %" PRIu32 " KiB", partition->label, partition->address,
             partition->size / 1024);
}

void app_main(void)
{
    const esp_app_desc_t *app = esp_app_get_description();
    ESP_LOGI(TAG, "%s %s (%s, ESP-IDF %s)", app->project_name, app->version, CONFIG_IDF_TARGET, app->idf_ver);

    log_partition(esp_ota_get_running_partition());

    const esp_partition_t *modules =
        esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_LITTLEFS, "modules");
    if (modules != NULL) {
        log_partition(modules);
    } else {
        ESP_LOGE(TAG, "no modules partition, the flashed partition table does not match this firmware");
    }

    /* With rollback enabled, an image started for the first time after OTA is rolled back at the next reset unless
     * it is confirmed here. Booting is all this app does; once there is a network, confirm only when it is up. */
    ESP_ERROR_CHECK(esp_ota_mark_app_valid_cancel_rollback());
}
