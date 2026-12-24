#include "prometheus_idf/hal.hpp"

#include "driver/gpio.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_private/esp_gpio_reserve.h"

namespace prometheus {

namespace {

constexpr int32_t kAdcMax = 4095;

#if SOC_ADC_DIFF_SUPPORTED
// ESP32-S31: a raw reading is a vector of comparator bits, and only the calibration driver can turn it into a number.
// Single-ended inputs go up to about 2 V, and 0 dB is the only attenuation it has.
constexpr adc_atten_t kAdcAttenuation = ADC_ATTEN_DB_0;
constexpr int32_t kAdcFullScaleMillivolts = 2000;
#else
constexpr adc_atten_t kAdcAttenuation = ADC_ATTEN_DB_12;
static_assert(SOC_ADC_RTC_MAX_BITWIDTH >= 12, "adc_read has to scale up on this chip");
#endif

}  // namespace

// --- GPIO ---

lanot_err_t IdfHal::claim(int gpio, PinUse use, bool output) {
  if (!GPIO_IS_VALID_GPIO(gpio) || (output && !GPIO_IS_VALID_OUTPUT_GPIO(gpio))) return LANOT_ERR_INVALID_ARG;
  if (pins_[gpio] == use) return LANOT_OK;
  // Taking over a pin of the flash crashes the chip, and a wrong configuration would do so at every boot. ESP-IDF
  // reserves outputs as well, so the pins that are ours already have to be told apart from those.
  if (pins_[gpio] != PinUse::kNone || esp_gpio_is_reserved(1ULL << gpio)) return LANOT_ERR_INVALID_STATE;
  pins_[gpio] = use;
  return LANOT_OK;
}

lanot_err_t IdfHal::gpio_mode(int gpio, lanot_gpio_mode_t mode) {
  const bool output = mode == LANOT_GPIO_OUTPUT;
  const lanot_err_t error = claim(gpio, PinUse::kGpio, output);
  if (error != LANOT_OK) return error;
  esp_gpio_revoke(1ULL << gpio);  // from an earlier call, or gpio_config warns about a conflict with ourselves

  gpio_config_t config = {};
  config.pin_bit_mask = 1ULL << gpio;
  config.mode = output ? GPIO_MODE_INPUT_OUTPUT : GPIO_MODE_INPUT;  // an output has to be readable too
  config.pull_up_en = GPIO_PULLUP_DISABLE;
  config.pull_down_en = GPIO_PULLDOWN_DISABLE;
  config.intr_type = GPIO_INTR_DISABLE;
  return gpio_config(&config);
}

lanot_err_t IdfHal::gpio_write(int gpio, bool level) {
  return gpio_set_level(static_cast<gpio_num_t>(gpio), level ? 1 : 0);
}

lanot_err_t IdfHal::gpio_read(int gpio, bool* level) {
  if (!GPIO_IS_VALID_GPIO(gpio)) return LANOT_ERR_INVALID_ARG;
  *level = gpio_get_level(static_cast<gpio_num_t>(gpio)) != 0;
  return LANOT_OK;
}

// --- ADC ---

lanot_err_t IdfHal::adc_prepare(adc_unit_t unit, adc_channel_t channel) {
  AdcUnit& adc = adc_[unit];
  if (adc.handle == nullptr) {
    adc_oneshot_unit_init_cfg_t config = {};
    config.unit_id = unit;
    const esp_err_t error = adc_oneshot_new_unit(&config, &adc.handle);
    if (error != ESP_OK) return error;
  }
#if SOC_ADC_DIFF_SUPPORTED
  if (adc.calibration == nullptr) {
    adc_cali_line_fitting_config_t config = {};
    config.unit_id = unit;
    config.atten = kAdcAttenuation;
    config.bitwidth = ADC_BITWIDTH_DEFAULT;
    const esp_err_t error = adc_cali_create_scheme_line_fitting(&config, &adc.calibration);
    if (error != ESP_OK) return error;
  }
#endif
  const uint32_t bit = 1u << channel;
  if ((adc.channels & bit) == 0) {
    adc_oneshot_chan_cfg_t config = {};
    config.atten = kAdcAttenuation;
    config.bitwidth = ADC_BITWIDTH_DEFAULT;
    const esp_err_t error = adc_oneshot_config_channel(adc.handle, channel, &config);
    if (error != ESP_OK) return error;
    adc.channels |= bit;
  }
  return LANOT_OK;
}

lanot_err_t IdfHal::adc_read(int gpio, int32_t* value) {
  adc_unit_t unit = ADC_UNIT_1;
  adc_channel_t channel = ADC_CHANNEL_0;
  esp_err_t error = adc_oneshot_io_to_channel(gpio, &unit, &channel);
  if (error == ESP_OK) error = adc_prepare(unit, channel);
  if (error != ESP_OK) return error;

  int reading = 0;
#if SOC_ADC_DIFF_SUPPORTED
  error = adc_oneshot_get_calibrated_result(adc_[unit].handle, adc_[unit].calibration, channel, &reading);
  if (error != ESP_OK) return error;
  const int32_t scaled = static_cast<int32_t>(reading) * kAdcMax / kAdcFullScaleMillivolts;
  *value = scaled < 0 ? 0 : (scaled > kAdcMax ? kAdcMax : scaled);
#else
  error = adc_oneshot_read(adc_[unit].handle, channel, &reading);
  if (error != ESP_OK) return error;
  *value = reading >> (SOC_ADC_RTC_MAX_BITWIDTH - 12);
#endif
  return LANOT_OK;
}

}  // namespace prometheus
