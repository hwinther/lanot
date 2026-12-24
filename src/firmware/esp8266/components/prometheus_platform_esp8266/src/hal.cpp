#include "prometheus_esp8266/hal.hpp"

#include "driver/adc.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "prometheus_esp8266/platform.hpp"
#include "rom/ets_sys.h"

namespace prometheus {

namespace {

constexpr int32_t kAdcMax = 4095;
constexpr int32_t kRawAdcMax = 1023;
constexpr uint16_t kAdcFailed = 0xffff;
constexpr uint8_t kAdcClockDivider = 8;  // the fastest there is

bool is_gpio(int gpio) { return gpio >= 0 && gpio < GPIO_PIN_COUNT; }

// Using a pin of the flash crashes the chip, and with a wrong configuration it would do so at every boot. The serial
// port is the way to correct one.
bool is_reserved(int gpio) { return (gpio >= 6 && gpio <= 11) || gpio == 1 || gpio == 3; }

}  // namespace

// --- GPIO ---

lanot_err_t Esp8266Hal::gpio_mode(int gpio, lanot_gpio_mode_t mode) {
  if (!is_gpio(gpio)) return LANOT_ERR_INVALID_ARG;
  if (is_reserved(gpio)) return LANOT_ERR_INVALID_STATE;

  gpio_config_t config = {};
  config.pin_bit_mask = 1UL << gpio;
  // An output can be read on this chip as it is
  config.mode = mode == LANOT_GPIO_OUTPUT ? GPIO_MODE_OUTPUT : GPIO_MODE_INPUT;
  config.pull_up_en = GPIO_PULLUP_DISABLE;
  config.pull_down_en = GPIO_PULLDOWN_DISABLE;
  config.intr_type = GPIO_INTR_DISABLE;
  return gpio_config(&config);
}

lanot_err_t Esp8266Hal::gpio_write(int gpio, bool level) {
  return gpio_set_level(static_cast<gpio_num_t>(gpio), level ? 1 : 0);
}

lanot_err_t Esp8266Hal::gpio_read(int gpio, bool* level) {
  if (!is_gpio(gpio)) return LANOT_ERR_INVALID_ARG;
  *level = gpio_get_level(static_cast<gpio_num_t>(gpio)) != 0;
  return LANOT_OK;
}

// --- ADC ---

lanot_err_t Esp8266Hal::adc_read(int gpio, int32_t* value) {
  if (gpio != kEsp8266AdcPin) return LANOT_ERR_INVALID_ARG;
  if (!adc_ready_) {
    adc_config_t config = {};
    config.mode = ADC_READ_TOUT_MODE;
    config.clk_div = kAdcClockDivider;
    const esp_err_t error = adc_init(&config);
    if (error != ESP_OK) return error;
    adc_ready_ = true;
  }
  uint16_t raw = kAdcFailed;
  const esp_err_t error = ::adc_read(&raw);
  if (error != ESP_OK) return error;
  if (raw == kAdcFailed) return LANOT_FAIL;
  *value = (static_cast<int32_t>(raw) * kAdcMax + kRawAdcMax / 2) / kRawAdcMax;
  return LANOT_OK;
}

// --- Time ---

void Esp8266Hal::delay_ms(uint32_t milliseconds) {
  const int64_t end = esp8266_time_us() + static_cast<int64_t>(milliseconds) * 1000;
  // vTaskDelay(1) can return right away, so the last tick (10 ms) is spent waiting for the clock instead
  const TickType_t ticks = milliseconds / portTICK_PERIOD_MS;
  if (ticks > 0) vTaskDelay(ticks);
  const int64_t left = end - esp8266_time_us();
  if (left > 0) ets_delay_us(static_cast<uint16_t>(left));  // at most a tick
}

uint32_t Esp8266Hal::millis() { return static_cast<uint32_t>(esp8266_time_us() / 1000); }

// --- Buses, not ported yet: src/firmware/esp8266/README.md tells what each needs ---

lanot_err_t Esp8266Hal::i2c_open(int, int, int) { return LANOT_ERR_NOT_SUPPORTED; }
lanot_err_t Esp8266Hal::i2c_probe(int, uint8_t, uint32_t) { return LANOT_ERR_NOT_SUPPORTED; }
lanot_err_t Esp8266Hal::i2c_transfer(const lanot_i2c_t&, const uint8_t*, size_t, uint8_t*, size_t, uint32_t) {
  return LANOT_ERR_NOT_SUPPORTED;
}
lanot_err_t Esp8266Hal::onewire_open(int) { return LANOT_ERR_NOT_SUPPORTED; }
lanot_err_t Esp8266Hal::onewire_reset(int, bool*) { return LANOT_ERR_NOT_SUPPORTED; }
lanot_err_t Esp8266Hal::onewire_write_bit(int, bool) { return LANOT_ERR_NOT_SUPPORTED; }
lanot_err_t Esp8266Hal::onewire_read_bit(int, bool*) { return LANOT_ERR_NOT_SUPPORTED; }
lanot_err_t Esp8266Hal::pulse_read(int, uint32_t, uint16_t*, size_t, size_t*) { return LANOT_ERR_NOT_SUPPORTED; }
lanot_err_t Esp8266Hal::pixels_write(int, const uint8_t*, size_t) { return LANOT_ERR_NOT_SUPPORTED; }

}  // namespace prometheus
