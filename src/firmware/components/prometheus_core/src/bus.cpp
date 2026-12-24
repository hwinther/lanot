// The buses of the C interface, on top of what the platform has.
#include <cstdlib>
#include <cstring>

#include "core_state.hpp"
#include "lanot/lanot_core.h"
#include "prometheus/config.hpp"

using namespace prometheus;

namespace {

// Time enough for clock stretching and for other tasks to run, on top of twice the time on the wire.
constexpr uint32_t kI2cMarginMs = 20;

uint32_t i2c_timeout_ms(uint32_t hz, size_t bytes) {
  // 9 bits per byte, and the address before a write and before a read
  const uint64_t bits = (static_cast<uint64_t>(bytes) + 2) * 9;
  return kI2cMarginMs + static_cast<uint32_t>(2 * bits * 1000 / hz);
}

// "0x3c" or "60"
bool parse_address(const char* text, uint8_t* address) {
  char* end = nullptr;
  const long value = strtol(text, &end, 0);
  // the rest is reserved by the I2C specification
  if (end == text || *end != '\0' || value < 0x08 || value > 0x77) return false;
  *address = static_cast<uint8_t>(value);
  return true;
}

// "i2c0"
bool parse_bus(const char* name, uint8_t* bus) {
  if (strncmp(name, "i2c", 3) != 0 || name[3] < '0' || name[3] >= '0' + kMaxI2cBuses || name[4] != '\0') return false;
  *bus = static_cast<uint8_t>(name[3] - '0');
  return true;
}

lanot_err_t i2c_transfer(const lanot_i2c_t* device, const uint8_t* out, size_t out_length, uint8_t* in,
                         size_t in_length) {
  if (g_core.hal == nullptr) return LANOT_ERR_INVALID_STATE;
  return g_core.hal->i2c_transfer(*device, out, out_length, in, in_length,
                                  i2c_timeout_ms(device->hz, out_length + in_length));
}

// One round of the search in Maxim application note 187: follows the known part of `rom` and takes the 0 branch at the
// last conflict that was not explored yet. *last_conflict is the bit where the next round has to take the 1 branch, or
// -1 when this was the last device.
lanot_err_t search_round(Hal& hal, int gpio, uint8_t rom[8], int* last_conflict) {
  bool present = false;
  lanot_err_t error = hal.onewire_reset(gpio, &present);
  if (error != LANOT_OK) return error;
  if (!present) return LANOT_ERR_NO_RESPONSE;
  const uint8_t search = 0xf0;
  error = lanot_onewire_write(gpio, &search, 1);

  int conflict = -1;
  for (int i = 0; i < 64 && error == LANOT_OK; ++i) {
    const uint8_t mask = static_cast<uint8_t>(1u << (i % 8));
    bool bit = false;
    bool complement = false;
    error = hal.onewire_read_bit(gpio, &bit);
    if (error == LANOT_OK) error = hal.onewire_read_bit(gpio, &complement);
    if (error != LANOT_OK) break;
    if (bit && complement) return LANOT_ERR_NO_RESPONSE;  // all devices have gone quiet
    if (!bit && !complement) {
      bit = i == *last_conflict || (i < *last_conflict && (rom[i / 8] & mask) != 0);
      if (!bit) conflict = i;
    }
    rom[i / 8] = static_cast<uint8_t>(bit ? rom[i / 8] | mask : rom[i / 8] & ~mask);
    error = hal.onewire_write_bit(gpio, bit);
  }
  *last_conflict = conflict;
  return error;
}

}  // namespace

extern "C" {

void lanot_delay_ms(uint32_t milliseconds) {
  if (g_core.hal != nullptr) g_core.hal->delay_ms(milliseconds);
}

uint32_t lanot_millis(void) { return g_core.hal != nullptr ? g_core.hal->millis() : 0; }

// --- I2C ---

lanot_err_t lanot_i2c_open(const lanot_config_t* cfg, uint8_t address, uint32_t hz, lanot_i2c_t* device) {
  if (g_core.hal == nullptr) return LANOT_ERR_INVALID_STATE;
  *device = {0, address, hz};
  const char* bus = lanot_config_str(cfg, "bus");
  if (bus == nullptr) bus = "i2c0";
  const char* address_text = lanot_config_str(cfg, "addr");
  if (!parse_bus(bus, &device->bus) ||
      (address_text != nullptr && !parse_address(address_text, &device->address))) {
    return LANOT_ERR_INVALID_ARG;
  }
  int32_t speed = 0;
  lanot_err_t error = lanot_config_int(cfg, "hz", &speed);
  if (error == LANOT_OK) {
    if (speed < 1000 || speed > 1000000) return LANOT_ERR_INVALID_ARG;
    device->hz = static_cast<uint32_t>(speed);
  } else if (error != LANOT_ERR_NOT_FOUND) {
    return error;
  }

  char pin[] = "i2c0.sda";
  pin[3] = bus[3];
  int sda = 0;
  int scl = 0;
  error = lanot_config_board_pin(cfg, pin, &sda);
  if (error != LANOT_OK) return error;
  memcpy(pin + 5, "scl", 3);
  error = lanot_config_board_pin(cfg, pin, &scl);
  if (error != LANOT_OK) return error;
  return g_core.hal->i2c_open(device->bus, sda, scl);
}

lanot_err_t lanot_i2c_probe(const lanot_i2c_t* device) {
  if (g_core.hal == nullptr) return LANOT_ERR_INVALID_STATE;
  return g_core.hal->i2c_probe(device->bus, device->address, kI2cMarginMs);
}

lanot_err_t lanot_i2c_write(const lanot_i2c_t* device, const uint8_t* data, size_t length) {
  return length == 0 ? LANOT_ERR_INVALID_ARG : i2c_transfer(device, data, length, nullptr, 0);
}

lanot_err_t lanot_i2c_read(const lanot_i2c_t* device, uint8_t* data, size_t length) {
  return length == 0 ? LANOT_ERR_INVALID_ARG : i2c_transfer(device, nullptr, 0, data, length);
}

lanot_err_t lanot_i2c_write_read(const lanot_i2c_t* device, const uint8_t* out, size_t out_length, uint8_t* in,
                                 size_t in_length) {
  if (out_length == 0 || in_length == 0) return LANOT_ERR_INVALID_ARG;
  return i2c_transfer(device, out, out_length, in, in_length);
}

// --- 1-Wire ---

lanot_err_t lanot_onewire_open(int gpio) {
  return g_core.hal != nullptr ? g_core.hal->onewire_open(gpio) : LANOT_ERR_INVALID_STATE;
}

lanot_err_t lanot_onewire_reset(int gpio) {
  if (g_core.hal == nullptr) return LANOT_ERR_INVALID_STATE;
  bool present = false;
  const lanot_err_t error = g_core.hal->onewire_reset(gpio, &present);
  return error != LANOT_OK || present ? error : LANOT_ERR_NO_RESPONSE;
}

lanot_err_t lanot_onewire_write(int gpio, const uint8_t* data, size_t length) {
  if (g_core.hal == nullptr) return LANOT_ERR_INVALID_STATE;
  lanot_err_t error = LANOT_OK;
  for (size_t i = 0; i < length * 8 && error == LANOT_OK; ++i) {
    error = g_core.hal->onewire_write_bit(gpio, (data[i / 8] >> (i % 8) & 1) != 0);
  }
  return error;
}

lanot_err_t lanot_onewire_read(int gpio, uint8_t* data, size_t length) {
  if (g_core.hal == nullptr) return LANOT_ERR_INVALID_STATE;
  memset(data, 0, length);
  for (size_t i = 0; i < length * 8; ++i) {
    bool bit = false;
    const lanot_err_t error = g_core.hal->onewire_read_bit(gpio, &bit);
    if (error != LANOT_OK) return error;
    if (bit) data[i / 8] = static_cast<uint8_t>(data[i / 8] | 1u << (i % 8));
  }
  return LANOT_OK;
}

lanot_err_t lanot_onewire_scan(int gpio, uint8_t (*roms)[8], size_t capacity, size_t* count) {
  *count = 0;
  if (g_core.hal == nullptr) return LANOT_ERR_INVALID_STATE;
  uint8_t rom[8] = {};
  int last_conflict = -1;
  while (*count < capacity) {
    const lanot_err_t error = search_round(*g_core.hal, gpio, rom, &last_conflict);
    if (error != LANOT_OK) return error;
    // a line that is stuck low looks like a device whose address is all zeros, checksum included
    if (rom[0] == 0 || lanot_onewire_crc8(rom, sizeof rom) != 0) return LANOT_FAIL;
    memcpy(roms[(*count)++], rom, sizeof rom);
    if (last_conflict < 0) break;
  }
  return LANOT_OK;
}

uint8_t lanot_onewire_crc8(const uint8_t* data, size_t length) {
  uint8_t crc = 0;
  for (size_t i = 0; i < length * 8; ++i) {
    const bool bit = ((crc ^ data[i / 8] >> (i % 8)) & 1) != 0;
    crc = static_cast<uint8_t>(crc >> 1 ^ (bit ? 0x8c : 0));  // x^8 + x^5 + x^4 + 1, the lowest bit first
  }
  return crc;
}

// --- Pulses and pixels ---

lanot_err_t lanot_pulse_read(int gpio, uint32_t low_ms, uint16_t* lengths, size_t capacity, size_t* count) {
  *count = 0;
  return g_core.hal != nullptr ? g_core.hal->pulse_read(gpio, low_ms, lengths, capacity, count)
                               : LANOT_ERR_INVALID_STATE;
}

lanot_err_t lanot_pixels_write(int gpio, const uint8_t* data, size_t length) {
  return g_core.hal != nullptr ? g_core.hal->pixels_write(gpio, data, length) : LANOT_ERR_INVALID_STATE;
}

}  // extern "C"
