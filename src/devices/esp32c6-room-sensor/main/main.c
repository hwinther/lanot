/*
 * Battery powered room sensor for ESP32-C6 (door switch, PIR, light switch).
 *
 * The chip spends its life in deep sleep. Each sensor pin wakes it when the
 * pin reaches the level its state machine asks for (see sensor_logic.h), and
 * a timer wakes it for heartbeats and motion deadlines.
 *
 * Wake-up is level triggered. If a pin changes between being read and the
 * chip falling asleep, the chip wakes again immediately, so no change is lost.
 *
 * Messages are "<room>_<source>_<state>" over ESP-NOW, the format
 * esp32-espnow-bridge already forwards to MQTT / Home Assistant.
 */
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

#include "sensor_logic.h"

static const char *TAG = "room_sensor";

#define SEND_ATTEMPTS 3
#define SEND_ACK_TIMEOUT_MS 200
#define MAX_CHANNEL 13
#define FIRST_RETRY_S 60

#define US_PER_S 1000000LL
#define HEARTBEAT_US (CONFIG_ROOM_SENSOR_HEARTBEAT_S * US_PER_S)
#define PIR_HOLD_US (CONFIG_ROOM_SENSOR_PIR_HOLD_S * US_PER_S)

#if CONFIG_ROOM_SENSOR_PIR_HOLD_S > 0
#define PIR_KIND SENSOR_MOTION
#else
#define PIR_KIND SENSOR_LEVEL
#endif

#if CONFIG_ROOM_SENSOR_SWITCH_BUTTON
#define SWITCH_KIND SENSOR_BUTTON
#else
#define SWITCH_KIND SENSOR_LEVEL
#endif

typedef struct {
    const char *source;    /* middle part of the message */
    int gpio;              /* LP GPIO 0-7, or -1 when not fitted */
    sensor_kind_t kind;
    const char *on_state;  /* state text when the logical state is on */
    const char *off_state; /* state text when it is off */
} sensor_t;

#define SENSOR_COUNT 3
static const sensor_t SENSORS[SENSOR_COUNT] = {
    {"door", CONFIG_ROOM_SENSOR_DOOR_GPIO, SENSOR_LEVEL, "closed", "open"},
    {"infra", CONFIG_ROOM_SENSOR_PIR_GPIO, PIR_KIND, "on", "off"},
    {"switch", CONFIG_ROOM_SENSOR_SWITCH_GPIO, SWITCH_KIND, "on", "off"},
};

/* Survives deep sleep, zeroed on power-on and reset. */
static RTC_DATA_ATTR struct {
    bool initialised;
    uint8_t channel;          /* channel the bridge last answered on */
    uint8_t acked_valid;      /* bit per sensor: bridge has acked a state */
    uint8_t acked_state;      /* bit per sensor: the state it acked */
    uint32_t retry_backoff_s; /* 0 when the last send succeeded */
    int64_t retry_due_us;     /* no sending before this time */
    int64_t heartbeat_due_us;
    sensor_state_t sensor[SENSOR_COUNT];
} s_rtc;

static uint8_t s_peer_mac[ESP_NOW_ETH_ALEN];
static TaskHandle_t s_main_task;
static volatile bool s_send_ok;
static bool s_radio_up;

/* Wall clock; keeps running through deep sleep. */
static int64_t now_us(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (int64_t)tv.tv_sec * US_PER_S + tv.tv_usec;
}

static void on_sent(const esp_now_send_info_t *info, esp_now_send_status_t status)
{
    s_send_ok = (status == ESP_NOW_SEND_SUCCESS);
    xTaskNotifyGive(s_main_task);
}

static void radio_start(void)
{
    if (s_radio_up) {
        return;
    }

#if CONFIG_ROOM_SENSOR_XIAO_ANTENNA
    /* XIAO ESP32C6: GPIO3 low powers the RF switch, GPIO14 low = onboard antenna. */
    gpio_config_t rf = {
        .pin_bit_mask = BIT64(GPIO_NUM_3) | BIT64(GPIO_NUM_14),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&rf);
    gpio_set_level(GPIO_NUM_3, 0);
    gpio_set_level(GPIO_NUM_14, 0);
#endif

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_channel(s_rtc.channel, WIFI_SECOND_CHAN_NONE));

    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_send_cb(on_sent));
    esp_now_peer_info_t peer = {.channel = 0, .ifidx = WIFI_IF_STA}; /* 0 = current channel */
    memcpy(peer.peer_addr, s_peer_mac, ESP_NOW_ETH_ALEN);
    ESP_ERROR_CHECK(esp_now_add_peer(&peer));

    s_radio_up = true;
}

/* One transmission; true when the bridge acknowledged it. */
static bool send_once(const char *msg)
{
    s_send_ok = false;
    ulTaskNotifyTake(pdTRUE, 0); /* drop any stale notification */
    if (esp_now_send(s_peer_mac, (const uint8_t *)msg, strlen(msg)) != ESP_OK) {
        return false;
    }
    if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(SEND_ACK_TIMEOUT_MS)) == 0) {
        return false;
    }
    return s_send_ok;
}

/*
 * Send with retries. The bridge sits on whatever channel its access point
 * uses, and that can change, so when the remembered channel stops answering
 * we try the others and remember the one that works.
 */
static bool send_msg(const char *msg)
{
    radio_start();

    for (int i = 0; i < SEND_ATTEMPTS; i++) {
        if (send_once(msg)) {
            ESP_LOGI(TAG, "sent %s", msg);
            return true;
        }
    }

    uint8_t original = s_rtc.channel;
    for (uint8_t ch = 1; ch <= MAX_CHANNEL; ch++) {
        if (ch == original) {
            continue;
        }
        esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
        if (send_once(msg)) {
            ESP_LOGI(TAG, "sent %s (bridge moved to channel %d)", msg, ch);
            s_rtc.channel = ch;
            return true;
        }
    }
    esp_wifi_set_channel(original, WIFI_SECOND_CHAN_NONE);
    ESP_LOGW(TAG, "no answer from bridge for %s", msg);
    return false;
}

static void sensors_init(void)
{
    for (size_t i = 0; i < SENSOR_COUNT; i++) {
        gpio_num_t pin = SENSORS[i].gpio;
        if (pin < 0) {
            continue;
        }
        /* Stay on the LP (RTC) side of the pad all the time: the pull
         * configured here is the one that stays active during deep sleep. */
        ESP_ERROR_CHECK(rtc_gpio_init(pin));
        ESP_ERROR_CHECK(rtc_gpio_set_direction(pin, RTC_GPIO_MODE_INPUT_ONLY));
        rtc_gpio_pullup_dis(pin);
#if CONFIG_ROOM_SENSOR_INTERNAL_PULLDOWN
        rtc_gpio_pulldown_en(pin);
#else
        rtc_gpio_pulldown_dis(pin);
#endif
    }
}

#if CONFIG_ROOM_SENSOR_BATTERY_GPIO >= 0
/* Battery voltage in millivolts, or -1 on failure. */
static int battery_read_mv(void)
{
    /* On ESP32-C6, ADC1 channel n is GPIO n. */
    adc_channel_t channel = (adc_channel_t)CONFIG_ROOM_SENSOR_BATTERY_GPIO;
    adc_oneshot_unit_handle_t adc;
    adc_oneshot_unit_init_cfg_t unit_cfg = {.unit_id = ADC_UNIT_1};
    if (adc_oneshot_new_unit(&unit_cfg, &adc) != ESP_OK) {
        return -1;
    }
    adc_oneshot_chan_cfg_t chan_cfg = {.atten = ADC_ATTEN_DB_12, .bitwidth = ADC_BITWIDTH_DEFAULT};
    adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id = ADC_UNIT_1,
        .chan = channel,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    adc_cali_handle_t cali;
    int pin_mv = -1;
    if (adc_oneshot_config_channel(adc, channel, &chan_cfg) == ESP_OK &&
        adc_cali_create_scheme_curve_fitting(&cali_cfg, &cali) == ESP_OK) {
        if (adc_oneshot_get_calibrated_result(adc, cali, channel, &pin_mv) != ESP_OK) {
            pin_mv = -1;
        }
        adc_cali_delete_scheme_curve_fitting(cali);
    }
    adc_oneshot_del_unit(adc);
    if (pin_mv < 0) {
        return -1;
    }
    return pin_mv * CONFIG_ROOM_SENSOR_BATTERY_DIVIDER_PERMILLE / 1000;
}
#endif

static bool parse_mac(const char *text, uint8_t mac[ESP_NOW_ETH_ALEN])
{
    unsigned int b[ESP_NOW_ETH_ALEN];
    if (sscanf(text, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) != ESP_NOW_ETH_ALEN) {
        return false;
    }
    for (int i = 0; i < ESP_NOW_ETH_ALEN; i++) {
        mac[i] = (uint8_t)b[i];
    }
    return true;
}

static void enter_deep_sleep(const arm_t arm[SENSOR_COUNT], int64_t wake_at_us)
{
    for (size_t i = 0; i < SENSOR_COUNT; i++) {
        if (SENSORS[i].gpio < 0 || arm[i] == ARM_NONE) {
            continue;
        }
        ESP_ERROR_CHECK(esp_sleep_enable_ext1_wakeup_io(
            BIT64(SENSORS[i].gpio), arm[i] == ARM_HIGH ? ESP_EXT1_WAKEUP_ANY_HIGH : ESP_EXT1_WAKEUP_ANY_LOW));
    }

    if (s_radio_up) {
        esp_wifi_stop();
    }
    ESP_LOGI(TAG, "awake for %lld ms, sleeping", esp_timer_get_time() / 1000);
    if (CONFIG_ROOM_SENSOR_PRE_SLEEP_DELAY_MS > 0) {
        vTaskDelay(pdMS_TO_TICKS(CONFIG_ROOM_SENSOR_PRE_SLEEP_DELAY_MS));
    }

    int64_t sleep_us = wake_at_us - now_us();
    if (sleep_us < 1000) {
        sleep_us = 1000; /* already due: wake again straight away */
    }
    ESP_ERROR_CHECK(esp_sleep_enable_timer_wakeup(sleep_us));
    esp_deep_sleep_start();
}

void app_main(void)
{
    s_main_task = xTaskGetCurrentTaskHandle();
    int64_t now = now_us();

    bool cold = !s_rtc.initialised; /* power-on or reset, not a wake-up */
    if (cold) {
        s_rtc.initialised = true;
        s_rtc.channel = CONFIG_ROOM_SENSOR_CHANNEL;
    }

    uint32_t causes = esp_sleep_get_wakeup_causes();
    uint64_t woke_pins = (causes & BIT(ESP_SLEEP_WAKEUP_EXT1)) ? esp_sleep_get_ext1_wakeup_status() : 0;

    /* A heartbeat resends every state, whether or not it changed. */
    bool heartbeat = cold || now >= s_rtc.heartbeat_due_us;
    if (heartbeat) {
        s_rtc.heartbeat_due_us = now + HEARTBEAT_US;
    }

    if (!parse_mac(CONFIG_ROOM_SENSOR_PEER_MAC, s_peer_mac)) {
        ESP_LOGE(TAG, "bad peer MAC \"%s\"", CONFIG_ROOM_SENSOR_PEER_MAC);
    }

    sensors_init();
    arm_t arm[SENSOR_COUNT];
    for (size_t i = 0; i < SENSOR_COUNT; i++) {
        arm[i] = ARM_NONE;
        if (SENSORS[i].gpio < 0) {
            continue;
        }
        bool level = rtc_gpio_get_level(SENSORS[i].gpio);
        if (cold) {
            sensor_reset(&s_rtc.sensor[i], level);
        }
        bool woke = woke_pins & BIT64(SENSORS[i].gpio);
        arm[i] = sensor_update(SENSORS[i].kind, &s_rtc.sensor[i], level, woke, now, PIR_HOLD_US);
        ESP_LOGI(TAG, "%s: pin %d state %d", SENSORS[i].source, level, s_rtc.sensor[i].state);
    }

    /* Report every state the bridge has not acked. After a failure we back
     * off, so an unreachable bridge does not drain the battery. */
    bool may_send = cold || now >= s_rtc.retry_due_us;
    bool pending = false;
    bool failed = false;
    bool sent = false;
    for (size_t i = 0; i < SENSOR_COUNT; i++) {
        if (SENSORS[i].gpio < 0) {
            continue;
        }
        bool state = s_rtc.sensor[i].state;
        bool acked = (s_rtc.acked_valid & BIT(i)) && (((s_rtc.acked_state & BIT(i)) != 0) == state);
        if (acked && !heartbeat) {
            continue;
        }
        if (!may_send) {
            pending = pending || !acked;
            continue;
        }
        char msg[64];
        snprintf(msg, sizeof(msg), "%s_%s_%s", CONFIG_ROOM_SENSOR_ROOM, SENSORS[i].source,
                 state ? SENSORS[i].on_state : SENSORS[i].off_state);
        if (send_msg(msg)) {
            s_rtc.acked_valid |= BIT(i);
            s_rtc.acked_state = (s_rtc.acked_state & ~BIT(i)) | (state ? BIT(i) : 0);
            sent = true;
        } else {
            s_rtc.acked_valid &= ~BIT(i);
            may_send = false; /* don't burn battery on the rest */
            pending = true;
            failed = true;
        }
    }

#if CONFIG_ROOM_SENSOR_BATTERY_GPIO >= 0
    if (heartbeat && may_send) {
        int mv = battery_read_mv();
        if (mv >= 0) {
            char msg[64];
            snprintf(msg, sizeof(msg), "%s_battery_%d", CONFIG_ROOM_SENSOR_ROOM, mv);
            send_msg(msg);
        }
    }
#endif

    if (failed) {
        uint32_t backoff = s_rtc.retry_backoff_s ? s_rtc.retry_backoff_s * 2 : FIRST_RETRY_S;
        if (backoff > CONFIG_ROOM_SENSOR_HEARTBEAT_S) {
            backoff = CONFIG_ROOM_SENSOR_HEARTBEAT_S;
        }
        s_rtc.retry_backoff_s = backoff;
        s_rtc.retry_due_us = now_us() + backoff * US_PER_S;
    } else if (sent) {
        s_rtc.retry_backoff_s = 0;
        s_rtc.retry_due_us = 0;
    }

    /* Wake for whichever comes first: heartbeat, a motion deadline, a retry. */
    int64_t wake_at = s_rtc.heartbeat_due_us;
    for (size_t i = 0; i < SENSOR_COUNT; i++) {
        int64_t deadline = s_rtc.sensor[i].deadline_us;
        if (SENSORS[i].gpio >= 0 && deadline != 0 && deadline < wake_at) {
            wake_at = deadline;
        }
    }
    if (pending && s_rtc.retry_due_us < wake_at) {
        wake_at = s_rtc.retry_due_us;
    }

    enter_deep_sleep(arm, wake_at);
}
