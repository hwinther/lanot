#include "prometheus/low_power_idf.hpp"

#include <sys/time.h>

#include <algorithm>
#include <cstring>

#include "driver/rtc_io.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_random.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "prometheus/battery_config.hpp"
#include "prometheus/node_update_idf.hpp"
#include "soc/soc_caps.h"

namespace prometheus {

namespace {

const char* const kTag = "low_power";

constexpr uint32_t kAcknowledgeTimeoutMs = 200;
constexpr int64_t kShortestSleepUs = 1000;

static_assert(kEsp32C6Pins.wake == (1u << SOC_RTCIO_PIN_COUNT) - 1, "the pins that can wake the chip");
static_assert(kEsp32C6Pins.analog == (1u << SOC_ADC_CHANNEL_NUM(0)) - 1, "the pins of ADC1");
static_assert(kBridgeAddressSize == ESP_NOW_ETH_ALEN, "a MAC address");

TaskHandle_t sending_task;
volatile bool acknowledged;

// In the WiFi task.
void on_sent(const esp_now_send_info_t*, esp_now_send_status_t status) {
  acknowledged = status == ESP_NOW_SEND_SUCCESS;
  xTaskNotifyGive(sending_task);
}

gpio_num_t num(int gpio) { return static_cast<gpio_num_t>(gpio); }

struct Received {
  uint8_t length;
  char data[ESP_NOW_MAX_DATA_LEN];
};
QueueHandle_t received_messages;
uint8_t listen_to[kBridgeAddressSize];

// In the WiFi task. Longer ones, which newer versions of ESP-NOW have, are not from a bridge.
void on_received(const esp_now_recv_info_t* info, const uint8_t* data, int length) {
  if (length <= 0 || length > ESP_NOW_MAX_DATA_LEN || (info->des_addr[0] & 1) != 0 ||
      memcmp(info->src_addr, listen_to, sizeof listen_to) != 0) {
    return;
  }
  Received message;
  message.length = static_cast<uint8_t>(length);
  memcpy(message.data, data, static_cast<size_t>(length));
  xQueueSend(received_messages, &message, 0);
}

}  // namespace

IdfLowPowerHal::IdfLowPowerHal() { sending_task = xTaskGetCurrentTaskHandle(); }

int64_t IdfLowPowerHal::now_us() {
  // esp_timer starts over with each wake-up, this does not
  timeval time;
  gettimeofday(&time, nullptr);
  return static_cast<int64_t>(time.tv_sec) * 1000000 + time.tv_usec;
}

WakeReason IdfLowPowerHal::wake_reason() {
  WakeReason reason = {};
  if ((esp_sleep_get_wakeup_causes() & BIT(ESP_SLEEP_WAKEUP_EXT1)) != 0) {
    reason.pins = esp_sleep_get_ext1_wakeup_status();
  }
  switch (esp_reset_reason()) {
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
    case ESP_RST_BROWNOUT:
    case ESP_RST_PWR_GLITCH:
    case ESP_RST_CPU_LOCKUP:
      reason.after_fault = true;
      break;
    default:
      break;
  }
  return reason;
}

// --- Pins ---

// The pin stays on the low-power side of the pad all the time: the pull-down set there is the one that works in deep sleep.
lanot_err_t IdfLowPowerHal::sensor_input(int gpio, bool pull_down) {
  ESP_RETURN_ON_ERROR(rtc_gpio_init(num(gpio)), kTag, "rtc_gpio_init");
  ESP_RETURN_ON_ERROR(rtc_gpio_set_direction(num(gpio), RTC_GPIO_MODE_INPUT_ONLY), kTag, "rtc_gpio_set_direction");
  ESP_RETURN_ON_ERROR(rtc_gpio_pullup_dis(num(gpio)), kTag, "rtc_gpio_pullup_dis");
  ESP_RETURN_ON_ERROR(pull_down ? rtc_gpio_pulldown_en(num(gpio)) : rtc_gpio_pulldown_dis(num(gpio)), kTag, "pull-down");
  // ESP-IDF freezes the pads that can wake the chip when it goes to sleep. Let go only now that the settings are back
  return rtc_gpio_hold_dis(num(gpio));
}

lanot_err_t IdfLowPowerHal::sensor_level(int gpio, bool* level) {
  *level = rtc_gpio_get_level(num(gpio)) != 0;
  return LANOT_OK;
}

lanot_err_t IdfLowPowerHal::read_millivolts(int gpio, int32_t* millivolts) {
  adc_unit_t unit = ADC_UNIT_1;
  adc_channel_t channel = ADC_CHANNEL_0;
  ESP_RETURN_ON_ERROR(adc_oneshot_io_to_channel(gpio, &unit, &channel), kTag, "no ADC on this pin");
  adc_oneshot_unit_init_cfg_t unit_config = {};
  unit_config.unit_id = unit;
  adc_oneshot_unit_handle_t adc = nullptr;
  ESP_RETURN_ON_ERROR(adc_oneshot_new_unit(&unit_config, &adc), kTag, "adc_oneshot_new_unit");

  adc_oneshot_chan_cfg_t channel_config = {};
  channel_config.atten = ADC_ATTEN_DB_12;
  channel_config.bitwidth = ADC_BITWIDTH_DEFAULT;
  esp_err_t error = adc_oneshot_config_channel(adc, channel, &channel_config);
  if (error == ESP_OK) {
    adc_cali_curve_fitting_config_t calibration_config = {};
    calibration_config.unit_id = unit;
    calibration_config.chan = channel;
    calibration_config.atten = channel_config.atten;
    calibration_config.bitwidth = channel_config.bitwidth;
    adc_cali_handle_t calibration = nullptr;
    error = adc_cali_create_scheme_curve_fitting(&calibration_config, &calibration);
    if (error == ESP_OK) {
      int reading = 0;
      error = adc_oneshot_get_calibrated_result(adc, calibration, channel, &reading);
      *millivolts = reading;
      adc_cali_delete_scheme_curve_fitting(calibration);
    }
  }
  adc_oneshot_del_unit(adc);
  return error;
}

// --- Radio ---

lanot_err_t IdfLowPowerHal::radio_start(const uint8_t bridge[kBridgeAddressSize], uint8_t channel) {
  // The calibration of the radio is in there. Without it every start would calibrate again, which takes far longer than
  // sending
  ESP_RETURN_ON_ERROR(start_node_storage(), kTag, "NVS");
  ESP_RETURN_ON_ERROR(esp_netif_init(), kTag, "esp_netif_init");
  ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), kTag, "esp_event_loop_create_default");
  const wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
  ESP_RETURN_ON_ERROR(esp_wifi_init(&config), kTag, "esp_wifi_init");
  ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), kTag, "esp_wifi_set_storage");
  ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), kTag, "esp_wifi_set_mode");
  ESP_RETURN_ON_ERROR(esp_wifi_start(), kTag, "esp_wifi_start");
  wifi_started_ = true;
  ESP_RETURN_ON_ERROR(radio_set_channel(channel), kTag, "channel %d", channel);

  ESP_RETURN_ON_ERROR(esp_now_init(), kTag, "esp_now_init");
  ESP_RETURN_ON_ERROR(esp_now_register_send_cb(on_sent), kTag, "esp_now_register_send_cb");
  esp_now_peer_info_t peer = {};
  peer.channel = 0;  // whichever the radio is on
  peer.ifidx = WIFI_IF_STA;
  std::copy(bridge, bridge + kBridgeAddressSize, peer.peer_addr);
  std::copy(bridge, bridge + kBridgeAddressSize, bridge_);
  return esp_now_add_peer(&peer);
}

lanot_err_t IdfLowPowerHal::radio_set_channel(uint8_t channel) {
  return esp_wifi_set_channel(channel, WIFI_SECOND_CHAN_NONE);
}

bool IdfLowPowerHal::radio_send(const char* data, size_t length) {
  // A search over all channels takes a while, and only a call that hangs is a fault
  if (esp_task_wdt_status(nullptr) == ESP_OK) esp_task_wdt_reset();
  acknowledged = false;
  ulTaskNotifyTake(pdTRUE, 0);  // from a message whose answer came too late
  if (esp_now_send(bridge_, reinterpret_cast<const uint8_t*>(data), length) != ESP_OK) return false;
  return ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(kAcknowledgeTimeoutMs)) != 0 && acknowledged;
}

lanot_err_t IdfLowPowerHal::radio_listen() {
  if (received_messages != nullptr) return LANOT_OK;
  std::copy(bridge_, bridge_ + kBridgeAddressSize, listen_to);
  received_messages = xQueueCreate(4, sizeof(Received));
  if (received_messages == nullptr) return LANOT_ERR_NO_MEM;
  return esp_now_register_recv_cb(on_received);
}

size_t IdfLowPowerHal::radio_receive(char* data, size_t size, int64_t until_us) {
  Received message;
  while (true) {
    const int64_t left_ms = (until_us - now_us() + 999) / 1000;
    if (left_ms <= 0) return 0;
    if (xQueueReceive(received_messages, &message, pdMS_TO_TICKS(static_cast<uint32_t>(left_ms))) != pdTRUE) continue;
    if (message.length > size) continue;
    memcpy(data, message.data, message.length);
    return message.length;
  }
}

// Truly random while the radio is on.
void IdfLowPowerHal::random(uint8_t* data, size_t size) { esp_fill_random(data, size); }

void IdfLowPowerHal::radio_stop() {
  esp_now_deinit();
  esp_wifi_stop();
  esp_wifi_deinit();
}

// --- Sleep ---

void IdfLowPowerHal::deep_sleep(const SleepPlan& plan) {
  if (wifi_started_) esp_wifi_stop();
  for (size_t i = 0; i < plan.pin_count; ++i) {
    const WakePin& pin = plan.pins[i];
    const esp_err_t error = esp_sleep_enable_ext1_wakeup_io(
        BIT64(pin.gpio), pin.level ? ESP_EXT1_WAKEUP_ANY_HIGH : ESP_EXT1_WAKEUP_ANY_LOW);
    if (error != ESP_OK) ESP_LOGE(kTag, "GPIO %d will not wake the chip: %s", pin.gpio, esp_err_to_name(error));
  }
  if (plan.wake_at_us != SleepPlan::kNever) {
    esp_sleep_enable_timer_wakeup(static_cast<uint64_t>(std::max(plan.wake_at_us - now_us(), kShortestSleepUs)));
  }
  // The ROM prints a few hundred characters at 115200 baud otherwise, every time
  esp_deep_sleep_disable_rom_logging();
  esp_deep_sleep_start();
}

}  // namespace prometheus
