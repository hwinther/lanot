// The Hal interface of the core on ESP-IDF.
#pragma once

#include <cstdint>

#include "driver/i2c_master.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_oneshot.h"
#include "prometheus/limits.hpp"
#include "prometheus/platform.hpp"
#include "soc/soc_caps.h"

namespace prometheus {

// Not thread safe by itself: the core calls it with the platform lock held.
class IdfHal final : public Hal {
 public:
  IdfHal() = default;
  IdfHal(const IdfHal&) = delete;
  IdfHal& operator=(const IdfHal&) = delete;

  lanot_err_t gpio_mode(int gpio, lanot_gpio_mode_t mode) override;
  lanot_err_t gpio_write(int gpio, bool level) override;
  lanot_err_t gpio_read(int gpio, bool* level) override;
  // 0 to 4095 on every chip, over the input range of its ADC.
  lanot_err_t adc_read(int gpio, int32_t* value) override;

  void delay_ms(uint32_t milliseconds) override;
  uint32_t millis() override;

  lanot_err_t i2c_open(int bus, int sda, int scl) override;
  lanot_err_t i2c_probe(int bus, uint8_t address, uint32_t timeout_ms) override;
  lanot_err_t i2c_transfer(const lanot_i2c_t& device, const uint8_t* out, size_t out_length, uint8_t* in,
                           size_t in_length, uint32_t timeout_ms) override;

  lanot_err_t onewire_open(int gpio) override;
  lanot_err_t onewire_reset(int gpio, bool* present) override;
  lanot_err_t onewire_write_bit(int gpio, bool bit) override;
  lanot_err_t onewire_read_bit(int gpio, bool* bit) override;

  lanot_err_t pulse_read(int gpio, uint32_t low_ms, uint16_t* lengths, size_t capacity, size_t* count) override;
  lanot_err_t pixels_write(int gpio, const uint8_t* data, size_t length) override;

 private:
  struct AdcUnit {
    adc_oneshot_unit_handle_t handle;
    adc_cali_handle_t calibration;  // only on chips that need it
    uint32_t channels;              // the ones that are configured, as a bit mask
  };
  // What a pin is used for. A pin keeps its use until the next reset; the module that had it can start again on it, and
  // a module that wants it for something else gets LANOT_ERR_INVALID_STATE.
  enum class PinUse : uint8_t { kNone, kGpio, kI2c, kOnewire, kPulse, kPixels };
  lanot_err_t claim(int gpio, PinUse use, bool output);
  lanot_err_t claim_open_drain(int gpio, PinUse use);

  PinUse pins_[SOC_GPIO_PIN_COUNT] = {};

  lanot_err_t adc_prepare(adc_unit_t unit, adc_channel_t channel);

  AdcUnit adc_[SOC_ADC_PERIPH_NUM] = {};

  // One handle per speed, whose address changes with each transfer. A handle for every device would be allocated and
  // freed each time that `rescan` starts one.
  struct I2cSpeed {
    i2c_master_dev_handle_t handle;
    uint32_t hz;
    uint8_t address;
  };
  struct I2cBus {
    i2c_master_bus_handle_t handle;
    int sda;
    int scl;
    I2cSpeed speeds[4];
  };
  lanot_err_t i2c_device(const lanot_i2c_t& device, uint32_t timeout_ms, i2c_master_dev_handle_t* handle);

  I2cBus i2c_[kMaxI2cBuses] = {};
};

}  // namespace prometheus
