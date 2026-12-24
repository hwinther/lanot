// I2C, 1-Wire, pulses and pixels on ESP-IDF. Not tried on hardware; the README says where the timing comes from.
#include "driver/gpio.h"
#include "driver/rmt_rx.h"
#include "driver/rmt_tx.h"
#include "esp_private/esp_gpio_reserve.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "hal/gpio_ll.h"
#include "prometheus_idf/hal.hpp"

namespace prometheus {

namespace {

gpio_num_t num(int gpio) { return static_cast<gpio_num_t>(gpio); }

}  // namespace

// Open drain with a pull-up, and let go. Only configured the first time.
lanot_err_t IdfHal::claim_open_drain(int gpio, PinUse use) {
  const bool configured = GPIO_IS_VALID_GPIO(gpio) && pins_[gpio] == use;
  const lanot_err_t error = claim(gpio, use, true);
  if (error != LANOT_OK) return error;
  gpio_set_level(num(gpio), 1);
  if (configured) return LANOT_OK;
  gpio_config_t config = {};
  config.pin_bit_mask = 1ULL << gpio;
  config.mode = GPIO_MODE_INPUT_OUTPUT_OD;
  config.pull_up_en = GPIO_PULLUP_ENABLE;
  config.pull_down_en = GPIO_PULLDOWN_DISABLE;
  config.intr_type = GPIO_INTR_DISABLE;
  return gpio_config(&config);
}

// --- Time ---

void IdfHal::delay_ms(uint32_t milliseconds) {
  const int64_t end = esp_timer_get_time() + static_cast<int64_t>(milliseconds) * 1000;
  // vTaskDelay(1) can return right away, so the last tick is spent waiting for the clock instead
  const TickType_t ticks = pdMS_TO_TICKS(milliseconds);
  if (ticks > 0) vTaskDelay(ticks);
  const int64_t left = end - esp_timer_get_time();
  if (left > 0) esp_rom_delay_us(static_cast<uint32_t>(left));
}

uint32_t IdfHal::millis() { return static_cast<uint32_t>(esp_timer_get_time() / 1000); }

// --- I2C ---

lanot_err_t IdfHal::i2c_open(int bus, int sda, int scl) {
  if (bus < 0 || bus >= kMaxI2cBuses || sda == scl) return LANOT_ERR_INVALID_ARG;
  I2cBus& entry = i2c_[bus];
  if (entry.handle != nullptr) return entry.sda == sda && entry.scl == scl ? LANOT_OK : LANOT_ERR_INVALID_STATE;
  lanot_err_t error = claim(sda, PinUse::kI2c, true);
  if (error == LANOT_OK) error = claim(scl, PinUse::kI2c, true);
  if (error != LANOT_OK) return error;

  i2c_master_bus_config_t config = {};
  config.i2c_port = -1;  // any; a chip with one controller gives an error for the second bus
  config.sda_io_num = num(sda);
  config.scl_io_num = num(scl);
  config.clk_source = I2C_CLK_SRC_DEFAULT;
  config.glitch_ignore_cnt = 7;  // recommended by ESP-IDF
  // Too weak for a bus in use, but it lets a bus with nothing on it answer "no device" instead of hanging
  config.flags.enable_internal_pullup = 1;
  error = i2c_new_master_bus(&config, &entry.handle);
  if (error != ESP_OK) {
    entry.handle = nullptr;
    return error;
  }
  entry.sda = sda;
  entry.scl = scl;
  return LANOT_OK;
}

lanot_err_t IdfHal::i2c_probe(int bus, uint8_t address, uint32_t timeout_ms) {
  if (bus < 0 || bus >= kMaxI2cBuses || i2c_[bus].handle == nullptr) return LANOT_ERR_INVALID_STATE;
  const esp_err_t error = i2c_master_probe(i2c_[bus].handle, address, static_cast<int>(timeout_ms));
  return error == ESP_ERR_NOT_FOUND ? LANOT_ERR_NO_RESPONSE : error;
}

lanot_err_t IdfHal::i2c_device(const lanot_i2c_t& device, uint32_t timeout_ms, i2c_master_dev_handle_t* handle) {
  if (device.bus >= kMaxI2cBuses || i2c_[device.bus].handle == nullptr) return LANOT_ERR_INVALID_STATE;
  I2cBus& bus = i2c_[device.bus];
  for (I2cSpeed& speed : bus.speeds) {
    if (speed.handle == nullptr) {
      i2c_device_config_t config = {};
      config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
      config.device_address = device.address;
      config.scl_speed_hz = device.hz;
      const esp_err_t error = i2c_master_bus_add_device(bus.handle, &config, &speed.handle);
      if (error != ESP_OK) {
        speed.handle = nullptr;
        return error;
      }
      speed.hz = device.hz;
      speed.address = device.address;
    }
    if (speed.hz != device.hz) continue;
    if (speed.address != device.address) {
      const esp_err_t error =
          i2c_master_device_change_address(speed.handle, device.address, static_cast<int>(timeout_ms));
      if (error != ESP_OK) return error;
      speed.address = device.address;
    }
    *handle = speed.handle;
    return LANOT_OK;
  }
  return LANOT_ERR_NO_MEM;  // more than four different speeds on one bus
}

lanot_err_t IdfHal::i2c_transfer(const lanot_i2c_t& device, const uint8_t* out, size_t out_length, uint8_t* in,
                                 size_t in_length, uint32_t timeout_ms) {
  i2c_master_dev_handle_t handle = nullptr;
  const lanot_err_t error = i2c_device(device, timeout_ms, &handle);
  if (error != LANOT_OK) return error;
  // ESP-IDF answers ESP_ERR_INVALID_RESPONSE for a missing acknowledge, which is LANOT_ERR_NO_RESPONSE
  static_assert(ESP_ERR_INVALID_RESPONSE == LANOT_ERR_NO_RESPONSE, "the error codes are those of ESP-IDF");
  const int timeout = static_cast<int>(timeout_ms);
  if (in_length == 0) return i2c_master_transmit(handle, out, out_length, timeout);
  if (out_length == 0) return i2c_master_receive(handle, in, in_length, timeout);
  return i2c_master_transmit_receive(handle, out, out_length, in, in_length, timeout);
}

// --- 1-Wire ---

namespace {

portMUX_TYPE onewire_lock = portMUX_INITIALIZER_UNLOCKED;

// Microseconds, from Maxim application note 126, standard speed. The letters are the ones used there.
constexpr uint32_t kWrite1Low = 6;        // A
constexpr uint32_t kWrite1Rest = 64;      // B
constexpr uint32_t kWrite0Low = 60;       // C
constexpr uint32_t kWrite0Rest = 10;      // D
constexpr uint32_t kReadSample = 9;       // E
constexpr uint32_t kReadRest = 55;        // F
constexpr uint32_t kResetLow = 480;       // H
constexpr uint32_t kResetSample = 70;     // I
constexpr uint32_t kResetRest = 410;      // J

// Holds the line low and lets go; returns the level `sample` microseconds later. Without interrupts, and from RAM so that
// the flash cache cannot delay it: 15 microseconds after the start of a read slot the device lets go of the line.
IRAM_ATTR bool slot(int gpio, uint32_t low, uint32_t sample) {
  portENTER_CRITICAL(&onewire_lock);
  gpio_ll_set_level(&GPIO, gpio, 0);
  esp_rom_delay_us(low);
  gpio_ll_set_level(&GPIO, gpio, 1);
  if (sample > 0) esp_rom_delay_us(sample);
  const bool level = gpio_ll_get_level(&GPIO, gpio) != 0;
  portEXIT_CRITICAL(&onewire_lock);
  return level;
}

// The presence pulse comes 15 to 60 microseconds after the line is released, and lasts 60 to 240.
IRAM_ATTR bool sample_presence(int gpio) {
  portENTER_CRITICAL(&onewire_lock);
  gpio_ll_set_level(&GPIO, gpio, 1);
  esp_rom_delay_us(kResetSample);
  const bool level = gpio_ll_get_level(&GPIO, gpio) != 0;
  portEXIT_CRITICAL(&onewire_lock);
  return !level;
}

}  // namespace

lanot_err_t IdfHal::onewire_open(int gpio) { return claim_open_drain(gpio, PinUse::kOnewire); }

lanot_err_t IdfHal::onewire_reset(int gpio, bool* present) {
  if (!GPIO_IS_VALID_GPIO(gpio) || pins_[gpio] != PinUse::kOnewire) return LANOT_ERR_INVALID_STATE;
  *present = false;
  if (gpio_get_level(num(gpio)) == 0) return LANOT_ERR_TIMEOUT;  // held low, or no pull-up
  gpio_set_level(num(gpio), 0);
  esp_rom_delay_us(kResetLow);  // longer does no harm, so interrupts stay on
  *present = sample_presence(gpio);
  esp_rom_delay_us(kResetRest);
  return LANOT_OK;
}

lanot_err_t IdfHal::onewire_write_bit(int gpio, bool bit) {
  if (!GPIO_IS_VALID_GPIO(gpio) || pins_[gpio] != PinUse::kOnewire) return LANOT_ERR_INVALID_STATE;
  slot(gpio, bit ? kWrite1Low : kWrite0Low, 0);
  esp_rom_delay_us(bit ? kWrite1Rest : kWrite0Rest);
  return LANOT_OK;
}

lanot_err_t IdfHal::onewire_read_bit(int gpio, bool* bit) {
  if (!GPIO_IS_VALID_GPIO(gpio) || pins_[gpio] != PinUse::kOnewire) return LANOT_ERR_INVALID_STATE;
  *bit = slot(gpio, kWrite1Low, kReadSample);
  esp_rom_delay_us(kReadRest);
  return LANOT_OK;
}

// --- Pulses ---

namespace {

constexpr uint32_t kPulseResolutionHz = 1000000;
constexpr uint32_t kPulseGlitchNs = 1000;
constexpr uint32_t kPulseIdleNs = 500000;
constexpr uint32_t kPulseTimeoutMs = 50;

struct PulseDone {
  SemaphoreHandle_t semaphore;
  volatile size_t symbols;
};

IRAM_ATTR bool pulse_done(rmt_channel_handle_t, const rmt_rx_done_event_data_t* event, void* ctx) {
  PulseDone& done = *static_cast<PulseDone*>(ctx);
  done.symbols = event->num_symbols;
  BaseType_t woken = pdFALSE;
  xSemaphoreGiveFromISR(done.semaphore, &woken);
  return woken == pdTRUE;
}

// Symbols are two levels each; a length of 0 ends the recording.
size_t flatten(const rmt_symbol_word_t* symbols, size_t symbol_count, uint16_t* lengths, size_t capacity) {
  size_t count = 0;
  for (size_t i = 0; i < symbol_count * 2; ++i) {
    const rmt_symbol_word_t& symbol = symbols[i / 2];
    const unsigned level = i % 2 == 0 ? symbol.level0 : symbol.level1;
    const unsigned length = i % 2 == 0 ? symbol.duration0 : symbol.duration1;
    if (length == 0) break;
    // the first one is a high level for the caller, even when the end of our own low pulse was recorded as well
    if (count == 0 && level == 0 && capacity > 0) lengths[count++] = 0;
    if (count == capacity) break;
    lengths[count++] = static_cast<uint16_t>(length);
  }
  return count;
}

}  // namespace

// The RMT peripheral measures the pulses, so interrupts stay on for the 5 ms that a DHT takes to answer. The channel is
// only held for the measurement, so any number of sensors can share one.
lanot_err_t IdfHal::pulse_read(int gpio, uint32_t low_ms, uint16_t* lengths, size_t capacity, size_t* count) {
  *count = 0;
  lanot_err_t error = claim_open_drain(gpio, PinUse::kPulse);
  if (error != LANOT_OK) return error;

  StaticSemaphore_t semaphore_memory;
  PulseDone done = {xSemaphoreCreateBinaryStatic(&semaphore_memory), 0};
  // One block of channel memory: the 42 symbols of a DHT fit in the 48 of ESP32-C6 and ESP32-S31, and in the 64 of ESP32
  rmt_symbol_word_t symbols[SOC_RMT_MEM_WORDS_PER_CHANNEL] = {};
  rmt_rx_channel_config_t config = {};
  config.gpio_num = num(gpio);
  config.clk_src = RMT_CLK_SRC_DEFAULT;
  config.resolution_hz = kPulseResolutionHz;
  config.mem_block_symbols = SOC_RMT_MEM_WORDS_PER_CHANNEL;
  rmt_channel_handle_t channel = nullptr;
  // turns the input of the pin on and leaves its output alone
  error = rmt_new_rx_channel(&config, &channel);
  if (error != ESP_OK) return error;

  rmt_rx_event_callbacks_t callbacks = {};
  callbacks.on_recv_done = pulse_done;
  error = rmt_rx_register_event_callbacks(channel, &callbacks, &done);
  if (error == ESP_OK) error = rmt_enable(channel);
  if (error == ESP_OK) {
    gpio_set_level(num(gpio), 0);
    delay_ms(low_ms);
    // Recording starts at the first edge. It has to be ready before the line is let go: the answer comes within 20 us.
    rmt_receive_config_t receive = {};
    receive.signal_range_min_ns = kPulseGlitchNs;
    receive.signal_range_max_ns = kPulseIdleNs;
    error = rmt_receive(channel, symbols, sizeof symbols, &receive);
    gpio_set_level(num(gpio), 1);
    if (error == ESP_OK && xSemaphoreTake(done.semaphore, pdMS_TO_TICKS(kPulseTimeoutMs)) != pdTRUE) {
      error = LANOT_ERR_TIMEOUT;
    }
    rmt_disable(channel);
  }
  rmt_del_channel(channel);
  if (error == ESP_OK) *count = flatten(symbols, done.symbols, lengths, capacity);
  return error;
}

// --- Pixels ---

lanot_err_t IdfHal::pixels_write(int gpio, const uint8_t* data, size_t length) {
  if (length == 0) return LANOT_ERR_INVALID_ARG;
  lanot_err_t error = claim(gpio, PinUse::kPixels, true);
  if (error != LANOT_OK) return error;
  esp_gpio_revoke(1ULL << gpio);  // from last time; the channel reserves it again

  rmt_tx_channel_config_t config = {};
  config.gpio_num = num(gpio);
  config.clk_src = RMT_CLK_SRC_DEFAULT;
  config.resolution_hz = 10000000;  // 0.1 us
  // Two blocks, so that the interrupt that refills them can be 38 us late or more before the LEDs see a gap
  config.mem_block_symbols = 2 * SOC_RMT_MEM_WORDS_PER_CHANNEL;
  config.trans_queue_depth = 1;
  rmt_channel_handle_t channel = nullptr;
  error = rmt_new_tx_channel(&config, &channel);
  if (error != ESP_OK) return error;

  // Within the limits of WS2812B, WS2812B-V5 and SK6812: 0 is 0.3 us high and 0.9 low, 1 is 0.8 high and 0.4 low
  rmt_bytes_encoder_config_t encoding = {};
  encoding.bit0.level0 = 1;
  encoding.bit0.duration0 = 3;
  encoding.bit0.level1 = 0;
  encoding.bit0.duration1 = 9;
  encoding.bit1.level0 = 1;
  encoding.bit1.duration0 = 8;
  encoding.bit1.level1 = 0;
  encoding.bit1.duration1 = 4;
  encoding.flags.msb_first = 1;
  rmt_encoder_handle_t encoder = nullptr;
  error = rmt_new_bytes_encoder(&encoding, &encoder);
  if (error == ESP_OK) error = rmt_enable(channel);
  if (error == ESP_OK) {
    const rmt_transmit_config_t transmit = {};
    error = rmt_transmit(channel, encoder, data, length, &transmit);
    // 1.2 us per bit
    const int timeout_ms = 50 + static_cast<int>(length / 100);
    if (error == ESP_OK) error = rmt_tx_wait_all_done(channel, timeout_ms);
    esp_rom_delay_us(300);  // the LEDs take the new values when the line is low for 280 us
    rmt_disable(channel);
  }
  if (encoder != nullptr) rmt_del_encoder(encoder);
  rmt_del_channel(channel);
  // The channel has let go of the pin; a floating data line can look like data
  gpio_set_level(num(gpio), 0);
  gpio_config_t idle = {};
  idle.pin_bit_mask = 1ULL << gpio;
  idle.mode = GPIO_MODE_OUTPUT;
  idle.pull_down_en = GPIO_PULLDOWN_ENABLE;
  idle.intr_type = GPIO_INTR_DISABLE;
  gpio_config(&idle);
  return error;
}

}  // namespace prometheus
