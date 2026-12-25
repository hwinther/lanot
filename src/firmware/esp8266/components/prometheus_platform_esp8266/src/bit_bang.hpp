// The buses of the ESP8266 Hal in software: what to do with the pins and when, without anything from the chip, so that
// src/firmware/test/bit_bang_test.cpp can run it against simulated devices. hal_bus.cpp connects it to the pins.
//
// There is no hardware for any of these here: no I2C controller, no RMT. What each bus does with interrupts is the point
// of this file. The numbers are in src/firmware/esp8266/README.md.
#pragma once

#include <cstddef>
#include <cstdint>

#include "lanot/lanot_core.h"

// Code that runs without interrupts has to be in RAM. A section attribute on a template does not work in GCC, so these are
// inlined into functions that have one.
#define LANOT_INLINE inline __attribute__((always_inline))

namespace prometheus {

// `Clock` has cycles(), the cycle counter of the CPU. The tick interrupt of the SDK sets it to 0 every 10 ms, so with
// interrupts on it can go backwards; this then starts to count again, which makes the wait longer and never shorter.
template <typename Clock>
LANOT_INLINE void wait_since(Clock& clock, uint32_t start, uint32_t cycles) {
  for (;;) {
    const uint32_t now = clock.cycles();
    if (now < start) {
      start = now;
    } else if (now - start >= cycles) {
      return;
    }
  }
}

template <typename Clock>
LANOT_INLINE void wait_cycles(Clock& clock, uint32_t cycles) {
  wait_since(clock, clock.cycles(), cycles);
}

template <typename Clock>
LANOT_INLINE void wait_us(Clock& clock, uint32_t microseconds) {
  wait_cycles(clock, microseconds * Clock::kCyclesPerUs);
}

// --- I2C ---

// A master for one bus. The protocol has no longest time for anything the master does, so interrupts stay on all the time,
// and other tasks can run in the middle of a byte.
//
// `Pins` has sda(level) and scl(level), where high means letting go of the line, sda() and scl(), which read it, and
// cycles().
template <typename Pins>
class SoftI2c {
 public:
  // The timeout is how long the devices may hold the clock low in total. The rest of the time is known.
  SoftI2c(Pins& pins, uint32_t hz, uint32_t timeout_ms)
      : pins_(pins),
        // Low for longer than high, as fast mode wants: 1.4 and 1.1 us at 400 kHz, of at least 1.3 and 0.6
        low_(period(hz) * 11 / 20),
        high_(period(hz) - low_),
        patience_(timeout_ms * (1000 / kPollNs) * 1000) {}

  // A write, a read, or both with a repeated start between them. With no bytes at all it only looks for the device.
  lanot_err_t transfer(uint8_t address, const uint8_t* out, size_t out_length, uint8_t* in, size_t in_length) {
    lanot_err_t error = start_bus();
    if (error != LANOT_OK) return error;
    if (out_length > 0 || in_length == 0) {
      error = write_byte(static_cast<uint8_t>(address << 1));
      for (size_t i = 0; i < out_length && error == LANOT_OK; ++i) error = write_byte(out[i]);
      if (error == LANOT_OK && in_length > 0) error = repeat_start();
    }
    if (error == LANOT_OK && in_length > 0) {
      error = write_byte(static_cast<uint8_t>(address << 1 | 1));
      // Without an acknowledge after the last byte, so that the device lets go of the line
      for (size_t i = 0; i < in_length && error == LANOT_OK; ++i) error = read_byte(&in[i], i + 1 < in_length);
    }
    if (error == LANOT_ERR_TIMEOUT) {
      release();
      return error;
    }
    // Also after a missing acknowledge: the other devices are waiting for it
    const lanot_err_t stopped = stop();
    return error != LANOT_OK ? error : stopped;
  }

 private:
  static constexpr uint32_t kPollNs = 250;
  static constexpr int kRecoveryClocks = 9;  // a device that is sending waits for at most 8 bits and the acknowledge

  static uint32_t period(uint32_t hz) { return Pins::kCyclesPerUs * 1000000u / hz; }

  void release() {
    pins_.sda(true);
    pins_.scl(true);
  }

  void clock_low() {
    pins_.scl(false);
    fell_ = pins_.cycles();
  }

  // Lets go of the clock and waits until it is high: a device that needs more time holds it low.
  lanot_err_t clock_high() {
    pins_.scl(true);
    while (!pins_.scl()) {
      if (patience_ == 0) return LANOT_ERR_TIMEOUT;
      --patience_;
      wait_cycles(pins_, Pins::kCyclesPerUs * kPollNs / 1000);
    }
    return LANOT_OK;
  }

  // The data changes a little after the clock has gone down, for devices that see the two edges in the wrong order. Then it
  // needs time before the clock goes up, also when an interrupt came in between.
  void set_data(bool level) {
    wait_since(pins_, fell_, low_ / 4);
    pins_.sda(level);
    const uint32_t changed = pins_.cycles();
    wait_since(pins_, fell_, low_);
    wait_since(pins_, changed, low_ / 4);
  }

  lanot_err_t start_bus() {
    release();
    wait_cycles(pins_, low_);  // the shortest pause after the stop before this
    lanot_err_t error = clock_high();
    // A device that was interrupted while it sent a byte, by a reset of this chip for example, still holds the data line.
    // It lets go after some clocks.
    for (int i = 0; i < kRecoveryClocks && error == LANOT_OK && !pins_.sda(); ++i) {
      clock_low();
      wait_cycles(pins_, low_);
      error = clock_high();
      wait_cycles(pins_, high_);
      if (error == LANOT_OK && pins_.sda()) {
        clock_low();
        error = stop();
        wait_cycles(pins_, low_);
      }
    }
    if (error != LANOT_OK) return error;
    if (!pins_.sda()) return LANOT_ERR_TIMEOUT;
    start();
    return LANOT_OK;
  }

  void start() {
    pins_.sda(false);
    wait_cycles(pins_, high_);
    clock_low();
  }

  // The rest start with the clock low, and leave it low except after a stop.

  lanot_err_t repeat_start() {
    set_data(true);
    const lanot_err_t error = clock_high();
    if (error != LANOT_OK) return error;
    wait_cycles(pins_, low_);
    start();
    return LANOT_OK;
  }

  lanot_err_t stop() {
    set_data(false);
    const lanot_err_t error = clock_high();
    wait_cycles(pins_, high_);
    pins_.sda(true);
    return error;
  }

  // One clock: puts a bit on the line, or lets go of it with `true`, and tells what was on the line.
  lanot_err_t clock_bit(bool out, bool* in) {
    set_data(out);
    const lanot_err_t error = clock_high();
    if (error != LANOT_OK) return error;
    wait_cycles(pins_, high_);
    *in = pins_.sda();
    clock_low();
    return LANOT_OK;
  }

  lanot_err_t write_byte(uint8_t byte) {
    bool level = false;
    for (int bit = 7; bit >= 0; --bit) {
      const lanot_err_t error = clock_bit((byte >> bit & 1) != 0, &level);
      if (error != LANOT_OK) return error;
    }
    const lanot_err_t error = clock_bit(true, &level);
    if (error != LANOT_OK) return error;
    return level ? LANOT_ERR_NO_RESPONSE : LANOT_OK;
  }

  lanot_err_t read_byte(uint8_t* byte, bool acknowledge) {
    uint8_t value = 0;
    bool level = false;
    for (int bit = 0; bit < 8; ++bit) {
      const lanot_err_t error = clock_bit(true, &level);
      if (error != LANOT_OK) return error;
      value = static_cast<uint8_t>(value << 1 | (level ? 1 : 0));
    }
    *byte = value;
    return clock_bit(!acknowledge, &level);
  }

  Pins& pins_;
  const uint32_t low_;  // in cycles
  const uint32_t high_;
  uint32_t patience_;  // how many more times to look at a clock that is held low
  uint32_t fell_ = 0;  // when the clock last went down
};

// --- One wire at a time: 1-Wire, DHT and pixels ---
//
// `Line` has low() and high(), read(), cycles(), and lock() and unlock(), which turn interrupts off and on. For 1-Wire and
// DHT high() lets go of the line.

// Microseconds, from Maxim application note 126, standard speed. The letters are the ones used there. The values are the
// same as on the other chips, except that the line is read 1 us earlier: the bit of a device is only sure to be there for
// 15 us, and the code around the waits takes time as well.
namespace onewire {
constexpr uint32_t kWrite1Low = 6;     // A
constexpr uint32_t kWrite1Rest = 64;   // B
constexpr uint32_t kWrite0Low = 60;    // C
constexpr uint32_t kWrite0Rest = 10;   // D
constexpr uint32_t kReadSample = 8;    // E
constexpr uint32_t kReadRest = 56;     // F
constexpr uint32_t kResetLow = 480;    // H
constexpr uint32_t kResetSample = 70;  // I
constexpr uint32_t kResetRest = 410;   // J
}  // namespace onewire

// 480 us with interrupts on, since a longer pulse does no harm, and 70 us without: the answer of a device may be over 75 us
// after the line was released.
template <typename Line>
LANOT_INLINE bool onewire_presence(Line& line) {
  line.low();
  wait_us(line, onewire::kResetLow);
  line.lock();
  line.high();
  wait_us(line, onewire::kResetSample);
  const bool present = !line.read();
  line.unlock();
  wait_us(line, onewire::kResetRest);
  return present;
}

// 6 or 60 us without interrupts. A device reads the line 15 to 60 us after it went low, and takes a long pulse for a reset.
template <typename Line>
LANOT_INLINE void onewire_write(Line& line, bool bit) {
  line.lock();
  line.low();
  wait_us(line, bit ? onewire::kWrite1Low : onewire::kWrite0Low);
  line.high();
  line.unlock();
  wait_us(line, bit ? onewire::kWrite1Rest : onewire::kWrite0Rest);
}

// 14 us without interrupts. A device may let go of the line after 15.
template <typename Line>
LANOT_INLINE bool onewire_read(Line& line) {
  line.lock();
  line.low();
  wait_us(line, onewire::kWrite1Low);
  line.high();
  wait_us(line, onewire::kReadSample);
  const bool level = line.read();
  line.unlock();
  wait_us(line, onewire::kReadRest);
  return level;
}

// The longest level of a DHT is about 90 us.
constexpr uint32_t kPulseMaxUs = 200;
// How long to wait for the first one
constexpr uint32_t kPulseStartUs = 500;
// Interrupts that take longer than this at the start of a low pulse may have hidden the whole high pulse after it. The
// shortest low pulse is 48 us.
constexpr uint32_t kPulseMaxGapUs = 45;
// What is added when the tick interrupt was among them: it sets the counter to 0, so the time before it is not known
constexpr uint32_t kPulseTickUs = 25;

// Waits with interrupts off until the line has a level, and returns the cycles that took. `limit` or more: it did not.
template <typename Line>
LANOT_INLINE uint32_t cycles_until(Line& line, bool level, uint32_t limit) {
  const uint32_t start = line.cycles();
  uint32_t passed = 0;
  while (passed < limit && line.read() != level) passed = line.cycles() - start;
  return passed;
}

// Lets go of a line that is held low and measures the pulses that follow, for lanot_pulse_read(). Tasks may not switch
// meanwhile.
//
// A DHT sends for 4 to 5 ms, and only the length of its high pulses matters. Each comes after 50 us of low. Interrupts are
// let in at the start of every low pulse, so they are never off for more than one low and one high pulse. When they take
// nearly as long as the low pulse, the high one after it may have been missed: that is an error, not a wrong length. The
// lengths of the low pulses do not count the time that interrupts took.
template <typename Line>
LANOT_INLINE lanot_err_t read_pulses(Line& line, uint16_t* lengths, size_t capacity, size_t* count) {
  size_t used = 0;
  *count = 0;
  line.high();
  uint32_t waited = 0;
  for (; !line.read(); ++waited) {
    if (waited == kPulseMaxUs) return LANOT_ERR_TIMEOUT;  // held low, or no pull-up
    wait_us(line, 1);
  }
  for (waited = 0; line.read(); ++waited) {
    if (waited == kPulseStartUs) return LANOT_OK;  // nobody there
    wait_us(line, 1);
  }
  if (used < capacity) lengths[used++] = static_cast<uint16_t>(waited);

  constexpr uint32_t kLimit = kPulseMaxUs * Line::kCyclesPerUs;
  constexpr uint32_t kMaxGap = kPulseMaxGapUs * Line::kCyclesPerUs;
  constexpr uint32_t kTick = kPulseTickUs * Line::kCyclesPerUs;
  lanot_err_t result = LANOT_OK;
  uint32_t fell = line.cycles();
  for (;;) {
    line.lock();
    const uint32_t now = line.cycles();
    if ((now < fell ? now + kTick : now - fell) > kMaxGap || line.read()) {
      result = LANOT_FAIL;  // interrupts took too long
      break;
    }
    const uint32_t low = cycles_until(line, true, kLimit);
    if (low >= kLimit) {
      result = LANOT_ERR_TIMEOUT;
      break;
    }
    if (used < capacity) lengths[used++] = static_cast<uint16_t>(low / Line::kCyclesPerUs);
    const uint32_t high = cycles_until(line, false, kLimit);
    if (high >= kLimit) break;  // the end
    fell = line.cycles();
    if (used < capacity) lengths[used++] = static_cast<uint16_t>(high / Line::kCyclesPerUs);
    line.unlock();
  }
  line.unlock();
  *count = used;
  return result;
}

// Within the limits of WS2812B, WS2812B-V5 and SK6812, as on the other chips: 0 is 0.3 us high and 1 is 0.8 us, of 1.25.
// The code adds about 10 cycles to each level, counted in its disassembly: 0.06 us at 160 MHz.
constexpr uint32_t kPixelBitNs = 1250;
constexpr uint32_t kPixel0Ns = 250;
constexpr uint32_t kPixel1Ns = 750;
constexpr size_t kPixelBytes = 3;
// The LEDs show what they have when the line is low for some time: 50 us or 280 us in the datasheets, but some are said to
// do it after less than 10.
constexpr uint32_t kPixelMaxGapUs = 5;
constexpr uint32_t kPixelLatchUs = 300;
constexpr int kPixelAttempts = 4;

// Sends the bytes to a chain of WS2812. Tasks may not switch meanwhile.
//
// Interrupts are off for the 24 bits of one LED, 30 us, and let in between two LEDs. An interrupt that takes longer than
// the LEDs wait would make the rest of the data start at the first LED again, so everything is then sent again. LANOT_FAIL
// when no attempt went without; the last one is sent to its end all the same.
template <typename Line>
LANOT_INLINE lanot_err_t write_pixels(Line& line, const uint8_t* data, size_t length) {
  constexpr uint32_t kBit = Line::kCyclesPerUs * kPixelBitNs / 1000;
  constexpr uint32_t kHigh0 = Line::kCyclesPerUs * kPixel0Ns / 1000;
  constexpr uint32_t kHigh1 = Line::kCyclesPerUs * kPixel1Ns / 1000;
  constexpr uint32_t kMaxGap = Line::kCyclesPerUs * kPixelMaxGapUs;
  bool whole = false;
  for (int attempt = 1; attempt <= kPixelAttempts && !whole; ++attempt) {
    whole = true;
    line.lock();
    uint32_t start = line.cycles() - kBit;
    size_t left = kPixelBytes;  // of this LED
    for (size_t i = 0; i < length; ++i, --left) {
      if (left == 0) {
        left = kPixelBytes;
        const uint32_t before = line.cycles();
        line.unlock();
        line.lock();
        // Also when the counter went back to 0, since the tick interrupt has run then
        if (line.cycles() - before > kMaxGap) {
          whole = false;
          if (attempt < kPixelAttempts) break;
        }
        start = line.cycles() - kBit;
      }
      const uint32_t byte = data[i];
      for (uint32_t mask = 0x80; mask != 0; mask >>= 1) {
        const uint32_t high = (byte & mask) != 0 ? kHigh1 : kHigh0;
        while (line.cycles() - start < kBit) {
        }
        start = line.cycles();
        line.high();
        while (line.cycles() - start < high) {
        }
        line.low();
      }
    }
    line.unlock();
    wait_us(line, kPixelLatchUs);
  }
  return whole ? LANOT_OK : LANOT_FAIL;
}

}  // namespace prometheus
