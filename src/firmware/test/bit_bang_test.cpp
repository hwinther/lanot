// The software buses of ESP8266 against simulated wires. Time here is counted in CPU cycles: each look at the clock or a
// pin takes a few, and interrupts take some whenever they are on. So this shows that the order and the limits are right.
// How long the code itself takes on the chip it does not show.
#include "bit_bang.hpp"

#include "check.hpp"
#include "fake_devices.hpp"

using namespace prometheus;

namespace {

constexpr uint64_t kUs = 160;  // cycles

// A clock with interrupts. The tick interrupt of the SDK also sets the cycle counter to 0.
class SimClock {
 public:
  static constexpr uint32_t kCyclesPerUs = kUs;

  struct Interrupt {
    uint64_t at;
    uint64_t length;
    bool tick;
  };
  std::vector<Interrupt> interrupts;  // in order; a one that is over is removed
  uint64_t now = 0;
  uint64_t longest_lock = 0;

  uint32_t cycles() {
    pass(4);
    return static_cast<uint32_t>(now - counter_start_);
  }
  void lock() {
    CHECK(!locked_);
    locked_ = true;
    locked_at_ = now;
  }
  void unlock() {
    CHECK(locked_);
    locked_ = false;
    longest_lock = std::max(longest_lock, now - locked_at_);
    pass(60);
  }
  bool locked() const { return locked_; }
  // From now on, one every `every` cycles. The first of every 10 ms is the tick.
  void interrupt_often(uint64_t every, uint64_t length, size_t count) {
    constexpr uint64_t kTick = 10000 * kUs;
    for (size_t i = 1; i <= count; ++i) {
      interrupts.push_back({now + i * every, length, i * every / kTick != (i - 1) * every / kTick});
    }
  }

 protected:
  ~SimClock() = default;
  void pass(uint64_t cycles) {
    now += cycles;
    while (!locked_ && !interrupts.empty() && interrupts.front().at <= now) {
      if (interrupts.front().tick) counter_start_ = now;
      now += interrupts.front().length;
      interrupts.erase(interrupts.begin());
    }
  }

 private:
  uint64_t counter_start_ = 0;
  uint64_t locked_at_ = 0;
  bool locked_ = false;
};

// --- I2C ---

// Two open-drain lines with one device, down to the edges. It has registers of a byte, and can be slow, stuck or missing.
class I2cWires : public SimClock {
 public:
  uint8_t address = 0x3c;
  bool connected = true;
  uint64_t stretch = 0;         // how long it holds the clock after each byte
  int refuse_after = -1;        // how many bytes it accepts in a transfer
  int busy_bits = 0;            // so many clocks until it lets go of the data
  bool clock_stuck = false;     // something holds it low
  std::vector<uint8_t> written;
  std::vector<uint8_t> answers;  // what it sends
  int starts = 0;
  int stops = 0;
  // The shortest that were seen, in cycles
  uint64_t shortest_low = UINT64_MAX;
  uint64_t shortest_high = UINT64_MAX;
  uint64_t shortest_setup = UINT64_MAX;
  uint64_t shortest_hold = UINT64_MAX;
  std::string acknowledged;  // by the master, for each byte it read: y or n

  void sda(bool level) { drive(level, scl_out_); }
  void scl(bool level) { drive(sda_out_, level); }
  bool sda() {
    pass(4);
    settle();
    return data_;
  }
  bool scl() {
    pass(4);
    settle();
    return clock_;
  }
  bool idle() {
    settle();
    return sda_out_ && scl_out_ && data_ && clock_;
  }

 private:
  enum class State { kIdle, kAddress, kWrite, kRead, kIgnore };

  void drive(bool sda, bool scl) {
    pass(4);
    settle();  // before the change, or a clock that was let go of in the meantime would be missed
    if (sda != sda_out_ && !clock_ && clock_at_ != 0) shortest_hold = std::min(shortest_hold, now - clock_at_);
    sda_out_ = sda;
    scl_out_ = scl;
    settle();
  }

  void settle() {
    const bool clock = scl_out_ && !clock_stuck && now >= held_until_;
    // The device lets go of the clock at a time of its own, not when somebody looks
    const uint64_t when = clock && !clock_ && held_until_ > clock_at_ ? held_until_ : now;
    const bool data = sda_out_ && device_out_ && busy_bits == 0;
    if (clock != clock_) {
      uint64_t& shortest = clock ? shortest_low : shortest_high;
      if (clock_at_ != 0) shortest = std::min(shortest, when - clock_at_);
      clock_ = clock;
      clock_at_ = when;
      if (clock) {
        if (data_at_ != 0) shortest_setup = std::min(shortest_setup, when - data_at_);
        rise();
      } else {
        fall();
      }
      settle();
      return;
    }
    if (data == data_) return;
    data_ = data;
    data_at_ = now;
    if (!clock_) return;
    if (data) {
      ++stops;
      state_ = State::kIdle;
    } else {
      ++starts;
      state_ = State::kAddress;
      bits_ = 0;
      bytes_ = 0;
    }
  }

  void rise() {
    if (busy_bits > 0) --busy_bits;
    if (state_ == State::kIdle || state_ == State::kIgnore) return;
    if (bits_ < 8) {
      byte_ = static_cast<uint8_t>(byte_ << 1 | (data_ ? 1 : 0));
    } else if (state_ == State::kRead && !sending_ack_) {
      acknowledged += data_ ? 'n' : 'y';
      if (data_) state_ = State::kIgnore;
    }
  }

  void fall() {
    device_out_ = true;
    if (state_ == State::kIdle || state_ == State::kIgnore) return;
    if (fresh_start()) return;
    ++bits_;
    if (bits_ == 8 && !(state_ == State::kRead)) {
      bool accept = true;
      if (state_ == State::kAddress) {
        accept = connected && byte_ >> 1 == address;
      } else {
        accept = refuse_after < 0 || bytes_ < refuse_after;
        ++bytes_;
        if (accept) written.push_back(byte_);
      }
      device_out_ = !accept;
      sending_ack_ = true;
      if (!accept) state_ = State::kIgnore;
      return;
    }
    if (bits_ == 9) {
      if (state_ == State::kAddress) state_ = (byte_ & 1) != 0 ? State::kRead : State::kWrite;
      bits_ = 0;
      sending_ack_ = false;
      held_until_ = now + stretch;
      if (state_ == State::kRead) {
        sending_ = answers.empty() ? 0xff : answers.front();
        if (!answers.empty()) answers.erase(answers.begin());
      }
    }
    if (state_ == State::kRead && bits_ < 8) device_out_ = (sending_ >> (7 - bits_) & 1) != 0;
  }

  // The clock goes down after a start before the first bit
  bool fresh_start() {
    if (state_ != State::kAddress || starts == seen_starts_) return false;
    seen_starts_ = starts;
    return true;
  }

  bool sda_out_ = true;
  bool scl_out_ = true;
  bool device_out_ = true;
  bool data_ = true;
  bool clock_ = true;
  uint64_t clock_at_ = 0;
  uint64_t data_at_ = 0;
  uint64_t held_until_ = 0;
  State state_ = State::kIdle;
  int bits_ = 0;
  int bytes_ = 0;
  int seen_starts_ = 0;
  uint8_t byte_ = 0;
  uint8_t sending_ = 0;
  bool sending_ack_ = false;
};

lanot_err_t transfer(I2cWires& wires, uint8_t address, const Bytes& out, Bytes& in, uint32_t hz = 400000,
                     uint32_t timeout_ms = 20) {
  SoftI2c<I2cWires> master(wires, hz, timeout_ms);
  return master.transfer(address, out.data(), out.size(), in.data(), in.size());
}

std::string hex(const Bytes& data) {
  std::string text;
  for (const uint8_t byte : data) {
    char digits[3];
    snprintf(digits, sizeof digits, "%02x", byte);
    text += digits;
  }
  return text;
}

void test_i2c() {
  Bytes nothing;
  {
    I2cWires wires;
    CHECK_EQ(transfer(wires, 0x3c, {}, nothing), LANOT_OK);
    CHECK_EQ(transfer(wires, 0x3d, {}, nothing), LANOT_ERR_NO_RESPONSE);
    CHECK_EQ(wires.starts, 2);
    CHECK_EQ(wires.stops, 2);  // also when nobody answers
    CHECK(wires.idle());

    CHECK_EQ(transfer(wires, 0x3c, {0x00, 0xa5, 0xff}, nothing), LANOT_OK);
    CHECK_STR(hex(wires.written), "00a5ff");

    wires.written.clear();
    wires.answers = {0x12, 0x00, 0xff, 0x81};
    Bytes in(4);
    CHECK_EQ(transfer(wires, 0x3c, {0xd0}, in), LANOT_OK);
    CHECK_STR(hex(wires.written), "d0");
    CHECK_STR(hex(in), "1200ff81");
    CHECK_STR(wires.acknowledged, "yyyn");  // the last one is refused, so that the device stops
    CHECK_EQ(wires.starts, 5);              // one of them repeated
    CHECK_EQ(wires.stops, 4);

    wires.answers = {0x42};
    Bytes one(1);
    CHECK_EQ(transfer(wires, 0x3c, {}, one), LANOT_OK);  // a read alone
    CHECK_STR(hex(one), "42");
    CHECK(wires.idle());

    wires.refuse_after = 2;
    wires.written.clear();
    const int stops = wires.stops;
    CHECK_EQ(transfer(wires, 0x3c, {1, 2, 3, 4}, nothing), LANOT_ERR_NO_RESPONSE);
    CHECK_STR(hex(wires.written), "0102");
    CHECK_EQ(wires.stops, stops + 1);
    CHECK_EQ(wires.longest_lock, uint64_t{0});  // interrupts were never off
  }
}

// The limits of the I2C specification, UM10204 table 10, with interrupts coming in anywhere.
void test_i2c_timing() {
  struct Limits {
    uint32_t hz;
    uint64_t low, high, setup;  // ns
  };
  for (const Limits limits : {Limits{100000, 4700, 4000, 250}, Limits{400000, 1300, 600, 100}}) {
    for (const uint64_t every : {0, 777, 1601, 5003}) {
      I2cWires wires;
      if (every != 0) wires.interrupt_often(every, 3 * kUs, 4000);
      wires.answers = {0x55, 0xaa, 0x0f};
      Bytes in(3);
      CHECK_EQ(transfer(wires, 0x3c, {0x10, 0xa5, 0x5a}, in, limits.hz), LANOT_OK);
      CHECK_STR(hex(wires.written), "10a55a");
      CHECK_STR(hex(in), "55aa0f");
      CHECK_EQ(wires.starts, 2);
      CHECK_EQ(wires.stops, 1);
      CHECK(wires.shortest_low * 1000 / kUs >= limits.low);
      CHECK(wires.shortest_high * 1000 / kUs >= limits.high);
      CHECK(wires.shortest_setup * 1000 / kUs >= limits.setup);
      CHECK(wires.shortest_hold * 1000 / kUs >= 300);  // what SMBus devices want
    }
  }
  // Close to the speed that was asked for: a picture of 1025 bytes takes 23 ms on the wire
  I2cWires wires;
  Bytes nothing;
  CHECK_EQ(transfer(wires, 0x3c, Bytes(1025, 0x40), nothing), LANOT_OK);
  CHECK(wires.now > 23000 * kUs);
  CHECK(wires.now < 25000 * kUs);
}

void test_i2c_trouble() {
  Bytes nothing;
  {
    // A device that needs time after each byte. The sum counts against the timeout
    I2cWires wires;
    wires.stretch = 3000 * kUs;
    wires.answers = {7, 8};
    Bytes in(2);
    CHECK_EQ(transfer(wires, 0x3c, {1}, in), LANOT_OK);
    CHECK_STR(hex(in), "0708");
    CHECK_EQ(transfer(wires, 0x3c, Bytes(10), nothing), LANOT_ERR_TIMEOUT);
    CHECK_EQ(transfer(wires, 0x3c, Bytes(10), nothing, 400000, 40), LANOT_OK);  // also works again after an error
  }
  {
    I2cWires wires;
    wires.clock_stuck = true;
    CHECK_EQ(transfer(wires, 0x3c, {1}, nothing), LANOT_ERR_TIMEOUT);
    CHECK(wires.now >= 20000 * kUs);
    CHECK(wires.now < 25000 * kUs);
    wires.clock_stuck = false;
    CHECK_EQ(transfer(wires, 0x3c, {1}, nothing), LANOT_OK);
  }
  // A device that was cut off while it sent, at every place in the byte
  for (int bits = 1; bits <= 9; ++bits) {
    I2cWires wires;
    wires.busy_bits = bits;
    CHECK_EQ(transfer(wires, 0x3c, {0x99}, nothing), LANOT_OK);
    CHECK_STR(hex(wires.written), "99");
    CHECK(wires.idle());
  }
  {
    I2cWires wires;
    wires.busy_bits = 1000000;  // a short circuit
    CHECK_EQ(transfer(wires, 0x3c, {1}, nothing), LANOT_ERR_TIMEOUT);
    CHECK(wires.now < 1000 * kUs);
  }
}

// --- 1-Wire ---

// One open-drain line with thermometers that are as slow or as fast as the datasheet allows.
class OnewireWire : public SimClock {
 public:
  FakeThermometers thermometers;
  bool reading = false;  // whether the slot that comes is one to read; a device knows this from the commands before
  uint64_t presence_after = 60 * kUs;
  uint64_t presence_length = 60 * kUs;
  uint64_t sampled_after = 15 * kUs;
  uint64_t valid_for = 15 * kUs;

  void low() {
    pass(4);
    if (!level_) return;
    level_ = false;
    fell_ = now;
    if (recovered_ != 0) CHECK(now - recovered_ >= kUs);
    if (reading && !thermometers.read_bit()) held_until_ = now + valid_for;
  }
  void high() {
    pass(4);
    if (level_) return;
    level_ = true;
    recovered_ = now;
    const uint64_t length = now - fell_;
    if (length >= 480 * kUs) {
      held_from_ = now + presence_after;
      held_until_ = thermometers.reset() ? held_from_ + presence_length : 0;
      reading = false;
      return;
    }
    CHECK(length <= 120 * kUs);
    held_from_ = 0;
    if (reading) {
      CHECK(length <= valid_for);
      return;
    }
    CHECK(length < sampled_after || length >= 60 * kUs);  // anything between may be read as either
    thermometers.write_bit(length < sampled_after);
  }
  bool read() {
    pass(4);
    return level_ && !(now >= held_from_ && now < held_until_);
  }

 private:
  bool level_ = true;
  uint64_t fell_ = 0;
  uint64_t recovered_ = 0;
  uint64_t held_from_ = 0;
  uint64_t held_until_ = 0;
};

// The rest of the core on top of it: commands, the search and the checksum.
class OnewireHal : public FakeHal {
 public:
  OnewireWire wire;

  lanot_err_t onewire_reset(int, bool* present) override {
    *present = onewire_presence(wire);
    return LANOT_OK;
  }
  lanot_err_t onewire_write_bit(int, bool bit) override {
    wire.reading = false;
    onewire_write(wire, bit);
    return LANOT_OK;
  }
  lanot_err_t onewire_read_bit(int, bool* bit) override {
    wire.reading = true;
    *bit = onewire_read(wire);
    return LANOT_OK;
  }
};

void test_onewire() {
  static FakePlatform platform;
  for (const uint64_t every : {0, 1009, 7919, 23456}) {
    OnewireHal hal;
    core_init(&platform, &hal);
    if (every != 0) hal.wire.interrupt_often(every, 40 * kUs, 20000);
    CHECK_EQ(lanot_onewire_reset(5), LANOT_ERR_NO_RESPONSE);

    const Bytes scratchpad = {0x91, 0x01, 0x4b, 0x46, 0x7f, 0xff, 0x0c, 0x10};
    for (const Bytes& rom : {Bytes{0x28, 1, 2, 3, 4, 5, 6}, Bytes{0x28, 1, 2, 3, 4, 5, 0x86}, Bytes{0x10, 9, 0, 0, 0, 0, 0}}) {
      hal.wire.thermometers.add(rom, scratchpad);
    }
    uint8_t roms[8][8];
    size_t count = 0;
    CHECK_EQ(lanot_onewire_scan(5, roms, 8, &count), LANOT_OK);
    CHECK_EQ(count, size_t{3});

    // The fastest answer that is allowed
    hal.wire.presence_after = 15 * kUs;
    CHECK_EQ(lanot_onewire_reset(5), LANOT_OK);
    uint8_t command[10] = {0x55};
    memcpy(command + 1, roms[1], 8);
    command[9] = 0xbe;
    uint8_t data[9] = {};
    CHECK_EQ(lanot_onewire_write(5, command, sizeof command), LANOT_OK);
    CHECK_EQ(lanot_onewire_read(5, data, sizeof data), LANOT_OK);
    CHECK_STR(hex(Bytes(data, data + 8)), hex(scratchpad));
    CHECK_EQ(static_cast<int>(lanot_onewire_crc8(data, 9)), 0);
    CHECK(hal.wire.longest_lock >= 70 * kUs);
    CHECK(hal.wire.longest_lock < 72 * kUs);
  }
}

// --- DHT ---

// A line whose device sends the pulses after it was released.
class DhtWire : public SimClock {
 public:
  explicit DhtWire(const std::vector<uint16_t>& pulses) : pulses_(pulses) {}
  bool stuck = false;

  void low() { pass(4); }
  void high() {
    pass(4);
    released_ = now;
  }
  bool read() {
    pass(4);
    if (stuck) return false;
    uint64_t end = released_;
    bool level = true;
    for (const uint16_t length : pulses_) {
      end += length * kUs;
      if (now < end) return level;
      level = !level;
    }
    return true;
  }

 private:
  const std::vector<uint16_t> pulses_;
  uint64_t released_ = 0;
};

// Through the driver, which has the limits between 0 and 1.
class DhtHal : public FakeHal {
 public:
  explicit DhtHal(DhtWire& wire) : wire_(wire) {}
  lanot_err_t pulse_read(int, uint32_t, uint16_t* lengths, size_t capacity, size_t* count) override {
    result = read_pulses(wire_, lengths, capacity, count);
    seen.assign(lengths, lengths + *count);
    CHECK(!wire_.locked());
    return result;
  }
  lanot_err_t result = LANOT_OK;
  std::vector<uint16_t> seen;

 private:
  DhtWire& wire_;
};

std::string read_dht(DhtWire& wire, lanot_err_t* result = nullptr) {
  static FakePlatform platform;
  DhtHal hal(wire);
  core_init(&platform, &hal);
  // The driver answers "timeout" for whatever goes wrong, and keeps its node while it was started once with a good answer
  std::vector<uint16_t> lengths(96);
  size_t count = 0;
  const lanot_err_t error = lanot_pulse_read(12, 18, lengths.data(), lengths.size(), &count);
  if (result != nullptr) *result = error;
  if (error != LANOT_OK) return "error";
  if (count == 0) return "nobody";
  if (count < 82) return "short";
  std::string text;
  uint8_t byte = 0;
  const size_t highs = count / 2;
  for (size_t bit = 0; bit < 40; ++bit) {
    byte = static_cast<uint8_t>(byte << 1 | (lengths[2 * (highs - 40 + bit)] >= 49 ? 1 : 0));
    if (bit % 8 != 7) continue;
    text += hex({byte});
  }
  return text;
}

void test_pulses() {
  const Bytes data = {0x28, 0x00, 0x17, 0xff, 0x3e};
  {
    DhtWire wire(dht_pulses(data));
    std::vector<uint16_t> lengths(96);
    size_t count = 0;
    CHECK_EQ(read_pulses(wire, lengths.data(), lengths.size(), &count), LANOT_OK);
    const std::vector<uint16_t> expected = dht_pulses(data);
    CHECK_EQ(count, expected.size());
    for (size_t i = 1; i < count; ++i) CHECK(lengths[i] <= expected[i] && lengths[i] + 2 >= expected[i]);
    // One low and one high pulse at most, and the wait for the end
    CHECK(wire.longest_lock < (50 + kPulseMaxUs + 2) * kUs);

    DhtWire again(dht_pulses(data));
    CHECK_EQ(read_pulses(again, lengths.data(), 10, &count), LANOT_OK);  // no room for the rest
    CHECK_EQ(count, size_t{10});
  }
  // Interrupts of up to 40 us are let in while the line is low, wherever they come. Not more than one per bit
  for (uint64_t every = 200; every < 1200; every += 37) {
    DhtWire wire(dht_pulses(data));
    wire.interrupt_often(every * kUs, 40 * kUs, 50);
    CHECK_STR(read_dht(wire), "280017ff3e");
  }
  // Longer ones make it fail. It may be short of pulses, or an error, but the answer is never wrong
  int failed = 0;
  for (uint64_t at = 300; at < 4000; at += 13) {
    DhtWire wire(dht_pulses(data));
    wire.interrupts.push_back({at * kUs, 100 * kUs, true});
    const std::string answer = read_dht(wire);
    if (answer != "280017ff3e") ++failed;
    CHECK(answer == "280017ff3e" || answer == "error" || answer == "short");
  }
  CHECK(failed > 0);
  // The slowest and the fastest that the datasheets of DHT11 and AM2302 allow
  std::vector<uint16_t> slow = {200, 85, 85};
  std::vector<uint16_t> fast = {20, 75, 75};
  for (int i = 0; i < 40; ++i) {
    slow.insert(slow.end(), {55, static_cast<uint16_t>(i % 2 != 0 ? 75 : 30)});
    fast.insert(fast.end(), {48, static_cast<uint16_t>(i % 2 != 0 ? 68 : 22)});
  }
  slow.push_back(56);
  fast.push_back(45);
  DhtWire slow_wire(slow);
  CHECK_STR(read_dht(slow_wire), "5555555555");
  DhtWire fast_wire(fast);
  CHECK_STR(read_dht(fast_wire), "5555555555");

  lanot_err_t error = LANOT_OK;
  DhtWire empty({});
  CHECK_STR(read_dht(empty), "nobody");
  CHECK(empty.now < 600 * kUs);
  CHECK_EQ(empty.longest_lock, uint64_t{0});
  DhtWire stuck({});
  stuck.stuck = true;
  CHECK_STR(read_dht(stuck, &error), "error");
  CHECK_EQ(error, LANOT_ERR_TIMEOUT);
  // Goes low in the middle and stays there
  std::vector<uint16_t> broken = dht_pulses(data);
  broken.resize(21);
  broken.push_back(60000);
  DhtWire broken_wire(broken);
  read_dht(broken_wire, &error);
  CHECK(error == LANOT_ERR_TIMEOUT);
  CHECK(broken_wire.longest_lock < 402 * kUs);
}

// --- Pixels ---

class PixelWire : public SimClock {
 public:
  uint64_t latch = 9 * kUs;  // the most impatient LEDs
  std::vector<std::string> shown;

  void high() {
    pass(4);
    if (fell_ != 0 && now - fell_ > latch) show();
    if (fell_ != 0 && now - fell_ <= latch) CHECK(now - fell_ >= 400 * kUs / 1000);
    rose_ = now;
    CHECK(locked());
  }
  void low() {
    pass(4);
    if (rose_ == 0) return;
    const uint64_t ns = (now - rose_) * 1000 / kUs;
    CHECK((ns >= 220 && ns <= 380) || (ns >= 580 && ns <= 1000));  // WS2812B-V5
    byte_ = static_cast<uint8_t>(byte_ << 1 | (ns > 500 ? 1 : 0));
    if (++bits_ == 8) {
      received_.push_back(byte_);
      bits_ = 0;
    }
    fell_ = now;
    rose_ = 0;
  }
  bool read() { return false; }
  // What the LEDs show in the end
  std::string finish() {
    CHECK(now - fell_ >= 280 * kUs);
    show();
    return shown.back();
  }

 private:
  void show() {
    shown.push_back(hex(received_));
    received_.clear();
    bits_ = 0;
  }
  Bytes received_;
  uint64_t rose_ = 0;
  uint64_t fell_ = 0;
  uint8_t byte_ = 0;
  int bits_ = 0;
};

void test_pixels() {
  const Bytes data = {0x00, 0xff, 0xa5, 0x01, 0x80, 0x7e, 0x55, 0xaa, 0x33};
  {
    PixelWire wire;
    CHECK_EQ(write_pixels(wire, data.data(), data.size()), LANOT_OK);
    CHECK_STR(wire.finish(), hex(data));
    CHECK_EQ(wire.shown.size(), size_t{1});
    CHECK(wire.longest_lock < 32 * kUs);  // one LED
  }
  {
    PixelWire wire;
    CHECK_EQ(write_pixels(wire, data.data(), 3), LANOT_OK);
    CHECK_STR(wire.finish(), hex({0x00, 0xff, 0xa5}));
  }
  // An interrupt that takes longer than the LEDs wait: it is all sent again, and right in the end
  for (uint64_t at = 5; at < 90; at += 5) {
    for (const bool tick : {false, true}) {
      PixelWire wire;
      wire.interrupts.push_back({at * kUs, 20 * kUs, tick});
      CHECK_EQ(write_pixels(wire, data.data(), data.size()), LANOT_OK);
      CHECK_STR(wire.finish(), hex(data));
    }
  }
  {
    // A short one does no harm
    PixelWire wire;
    wire.interrupts.push_back({40 * kUs, 3 * kUs, false});
    CHECK_EQ(write_pixels(wire, data.data(), data.size()), LANOT_OK);
    CHECK_STR(wire.finish(), hex(data));
    CHECK_EQ(wire.shown.size(), size_t{1});
  }
  {
    // One after every LED: it gives up, and says so
    PixelWire wire;
    wire.interrupt_often(20 * kUs, 15 * kUs, 1000);
    CHECK_EQ(write_pixels(wire, data.data(), data.size()), LANOT_FAIL);
    CHECK(!wire.locked());
    CHECK(wire.now < 5000 * kUs);
  }
}

}  // namespace

int main() {
  test_i2c();
  test_i2c_timing();
  test_i2c_trouble();
  test_onewire();
  test_pulses();
  test_pixels();
  return check::report();
}
