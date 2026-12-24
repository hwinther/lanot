// The Hal interface of the core on ESP-IDF.
#pragma once

#include <cstdint>

#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_oneshot.h"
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

 private:
  struct AdcUnit {
    adc_oneshot_unit_handle_t handle;
    adc_cali_handle_t calibration;  // only on chips that need it
    uint32_t channels;              // the ones that are configured, as a bit mask
  };
  lanot_err_t adc_prepare(adc_unit_t unit, adc_channel_t channel);

  AdcUnit adc_[SOC_ADC_PERIPH_NUM] = {};
};

}  // namespace prometheus
