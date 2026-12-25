// The drivers on fake buses. The expected answers come from the datasheets and from reading the MicroPython drivers in
// src/core/prometheus. golden_drivers_test compares with what the Python version answers.
#include <cstring>
#include <memory>

#include "check.hpp"
#include "fake_devices.hpp"
#include "lanot/lanot_drivers.h"

extern "C" {
#include "../components/prometheus_drivers/src/driver.h"
}

using namespace prometheus;

namespace {

FakePlatform platform;

std::string hex(const Bytes& data) {
  std::string text;
  for (const uint8_t byte : data) {
    char digits[3];
    snprintf(digits, sizeof digits, "%02x", byte);
    text += digits;
  }
  return text;
}

// A device configuration, started on a breadboard with everything.
class Rig {
 public:
  explicit Rig(const std::string& text, bool connected = true) : modules(root), dispatcher(root, platform) {
    if (connected) breadboard = std::make_unique<Breadboard>(hal);
    platform.logged.clear();
    core_init(&platform, &hal);
    open_commands(dispatcher);
    CHECK_EQ(config.parse(text.data(), text.size(), nullptr), LANOT_OK);
    const BoardPin pins[] = {{"i2c0.sda", 21}, {"i2c0.scl", 22}, {"spi0.sck", 18}, {"spi0.mosi", 23}, {"spi0.cs", 19}};
    CHECK_EQ(board.load("test", pins, 5), LANOT_OK);
  }
  lanot_err_t load() { return modules.load(config, board); }
  // Without the line end. "" is no answer at all.
  std::string udp(const std::string& command, const std::string& args = "") {
    std::string text = send_datagram(dispatcher, parser, args.empty() ? command + "\r\n" : command + "\r" + args + "\n");
    if (text.size() >= 2) text.resize(text.size() - 2);
    return text;
  }

  FakeHal hal;
  std::unique_ptr<Breadboard> breadboard;
  DeviceConfig config;
  BoardProfile board;
  Node root{"Root"};
  ModuleManager modules;
  Dispatcher dispatcher;
  FrameParser parser;
};

// The same digits as printf, whose floating point is right on the host.
void test_format() {
  const auto fixed = [](int64_t numerator, int64_t denominator, int decimals) {
    char text[DRIVER_FIXED_SIZE];
    const size_t length = driver_format_fixed(text, numerator, denominator, decimals);
    CHECK_EQ(length, strlen(text));
    return std::string(text);
  };
  const auto same = [&](int64_t numerator, int64_t denominator, int decimals) {
    char expected[64];
    snprintf(expected, sizeof expected, "%.*f", decimals,
             static_cast<double>(numerator) / static_cast<double>(denominator));
    CHECK_STR(fixed(numerator, denominator, decimals), expected);
  };
  for (int raw = 0; raw < 65536; raw += 7) {
    same(raw * INT64_C(165) - 40 * 65536, 65536, 6);  // HDC1080: exact as a double too
    same(raw * INT64_C(100), 65536, 6);
    same(raw - 32768, 16, 4);  // DS18B20
    same(raw - 32768, 16, 2);  // often exactly between two
  }
  CHECK_STR(fixed(0, 1, 0), "0");
  CHECK_STR(fixed(0, 10, 1), "0.0");
  CHECK_STR(fixed(-5, 10, 1), "-0.5");
  CHECK_STR(fixed(100, 1, 6), "100.000000");
  CHECK_STR(fixed(1, 1000000, 6), "0.000001");
  CHECK_STR(fixed(999999, 1000000, 2), "1.00");
}

void test_ssd1306() {
  Rig rig("[SSD1306 ssd]\nprefix = ss\n");
  CHECK_EQ(rig.load(), LANOT_OK);
  std::vector<Bytes>& written = rig.breadboard->ssd1306.written;
  CHECK_EQ(written.size(), 3u);
  // the sequence of ssd1306.py for 128x64
  CHECK_STR(hex(written.at(0)), "00ae200040a1a83fc8d300da12d580d9f1db3081ffa4a6ad308d14af");
  CHECK_STR(hex(written.at(1)), "0021007f220007");
  CHECK_EQ(written.at(2).size(), 1025u);
  CHECK_EQ(static_cast<int>(written.at(2)[0]), 0x40);
  CHECK_EQ(rig.hal.last_hz, 400000u);

  const auto frame = [&](const std::string& args, const std::string& reply) {
    written.clear();
    CHECK_STR(rig.udp("sst", args), reply);
    return written.size() == 2 ? Bytes(written[1].begin() + 1, written[1].end()) : Bytes(1024);
  };
  const auto part = [](const Bytes& data, size_t start, size_t length) {
    return hex(Bytes(data.begin() + static_cast<std::ptrdiff_t>(start),
                     data.begin() + static_cast<std::ptrdiff_t>(start + length)));
  };
  const auto lit = [](const Bytes& data) {
    int count = 0;
    for (const uint8_t byte : data) count += byte != 0 ? 1 : 0;
    return count;
  };
  Bytes data = frame("text=!", "!");
  CHECK_STR(part(data, 0, 8), "0000065f5f060000");
  CHECK_EQ(lit(data), 4);  // the earlier text is gone
  data = frame("text=!&x=5&y=10", "!");  // two pixels down in the second page
  CHECK_STR(part(data, 128 + 5, 8), "0000187c7c180000");
  CHECK_STR(part(data, 256 + 5, 8), "0000000101000000");
  data = frame("text=!&x=-3&y=-1", "!");  // outside on the left and at the top
  CHECK_STR(part(data, 0, 5), "2f2f030000");
  data = frame("text=%7f", "%7f");  // no URL decoding, as in Python
  data = frame("text=\x7f&x=124", "\x7f");  // outside on the right
  CHECK_STR(part(data, 120, 8), "000000007f414141");
  CHECK_EQ(lit(data), 4);
  CHECK_EQ(lit(frame("text=gone&x=2147483647&y=-2147483648", "gone")), 0);
  CHECK(lit(frame("", "No text set")) > 0);
  written.clear();
  CHECK_STR(rig.udp("sst", "text=a&x=left"), "");
  CHECK(written.empty());

  Rig small("[SSD1306 ssd]\nwidth = 64\nheight = 32\naddr = 0x3d\n");
  small.hal.i2c[{0, 0x3d}] = &small.breadboard->ssd1306;
  CHECK_EQ(small.load(), LANOT_OK);
  CHECK_EQ(static_cast<int>(small.breadboard->ssd1306.written.at(0)[7]), 31);
  CHECK_STR(hex(small.breadboard->ssd1306.written.at(1)), "0021205f220003");
  CHECK_EQ(small.breadboard->ssd1306.written.at(2).size(), 257u);
  Rig odd("[SSD1306 ssd]\nheight = 60\n");
  CHECK_EQ(odd.load(), LANOT_ERR_INVALID_ARG);
}

void test_dht() {
  Rig rig("[Dht11 dht11]\nprefix = d\npin = gpio4\n[Dht22 dht22]\nprefix = e\npin = gpio5\n");
  rig.hal.pulses[4] = dht_pulses({40, 0, 23, 5, 68});
  rig.hal.pulses[5] = dht_pulses({0x01, 0x91, 0x00, 0xfe, 0x90});
  CHECK_EQ(rig.load(), LANOT_OK);
  CHECK_EQ(rig.hal.last_low_ms, 18u);
  CHECK_STR(rig.udp("dv"), "23c40");
  CHECK_STR(rig.udp("dt"), "23");
  CHECK_STR(rig.udp("dh"), "40");
  CHECK_STR(rig.udp("ev"), "25.4c40.1");
  CHECK_STR(rig.udp("et"), "25.4");
  CHECK_STR(rig.udp("eh"), "40.1");
  rig.hal.pulses[5] = dht_pulses({0x02, 0x92, 0x81, 0x01, 0x16});  // 65.8 % and -25.7 degrees
  CHECK_STR(rig.udp("ev"), "-25.7c65.8");
  rig.hal.pulses[5] = dht_pulses({0x03, 0xe8, 0x80, 0x05, 0x70});  // the sign also when there is nothing before the point
  CHECK_STR(rig.udp("ev"), "-0.5c100.0");

  // without the first edges, which the recorder may miss
  std::vector<uint16_t> late = dht_pulses({30, 0, 20, 0, 50});
  late.erase(late.begin(), late.begin() + 2);
  rig.hal.pulses[4] = late;
  CHECK_STR(rig.udp("dm"), "");
  CHECK_STR(rig.udp("dt"), "20");
  rig.hal.pulses[4] = dht_pulses({30, 0, 21, 0, 50});  // wrong checksum
  CHECK_STR(rig.udp("dv"), "timeout");
  CHECK_STR(rig.udp("dt"), "20");
  rig.hal.pulses[4].resize(50);  // cut off
  CHECK_STR(rig.udp("dv"), "timeout");

  // `rescan` leaves a sensor alone that has just answered, and removes it when it is gone
  rig.hal.pulses[4].clear();
  CHECK_STR(rig.udp("dv"), "timeout");
  rig.udp("rescan");
  CHECK_STR(rig.udp("dt"), "20");
  rig.hal.clock_ms += 5000;
  rig.udp("rescan");
  CHECK_STR(rig.udp("cap"), "eh em et ev");
}

void test_ds18x20() {
  Rig rig("[Ds18x20 dsb]\nprefix = s\npin = gpio4\n");
  FakeThermometers& line = rig.breadboard->thermometers;
  CHECK_EQ(rig.load(), LANOT_OK);
  const uint32_t before = rig.hal.clock_ms;
  CHECK_STR(rig.udp("sv"), "25.0625");  // the example in the DS18B20 datasheet
  CHECK_EQ(rig.hal.clock_ms - before, 750u);
  CHECK_EQ(line.conversions, 1);
  // DS18S20 with 85 degrees, and another DS18B20 example, -10.125; found by `rescan`. 0x29 is not a thermometer.
  line.devices.clear();
  line.add({0x10, 1, 2, 3, 4, 5, 6}, {0xaa, 0x00, 0xff, 0xff, 0xff, 0xff, 0x0c, 0x10});
  line.add({0x29, 1, 2, 3, 4, 5, 6}, {0, 0, 0, 0, 0, 0, 0, 0});
  CHECK_STR(rig.udp("sv"), "timeout");
  rig.udp("rescan");
  CHECK_STR(rig.udp("sv"), "85.0000");
  line.add({0x28, 1, 2, 3, 4, 5, 6}, {0x5e, 0xff, 0xff, 0xff, 0x7f, 0xff, 0x02, 0x10});
  rig.udp("rescan");
  CHECK_STR(rig.udp("sv"), "-10.1250,85.0000");  // the order of the search in MicroPython
  line.devices[2].scratchpad[0] ^= 1;  // a disturbed bit
  CHECK_STR(rig.udp("sv"), "85.0000");
  line.devices.erase(line.devices.begin());
  line.devices.pop_back();
  rig.udp("rescan");
  CHECK_STR(rig.udp("cap"), "");
}

void test_ds1307() {
  Rig rig("[DS1307 ds1307]\nprefix = ds\n");
  ByteRegisters& clock = rig.breadboard->ds1307;
  clock.set(0, {0x35, 0x58, 0x03, 0x12, 0x11, 0x09, 0x11});
  CHECK_EQ(rig.load(), LANOT_OK);
  CHECK_STR(rig.udp("dsv"), "2011-9-11T03:58:35Z");
  CHECK_EQ(rig.hal.last_hz, 100000u);
  CHECK_STR(rig.udp("dsv", "value=now"), "2011-9-11T03:58:35Z");
  CHECK_STR(rig.udp("dsv", "value=2018-09-28T18:33:35Z"), "2018-9-28T18:33:35Z");
  CHECK_STR(hex(Bytes(clock.memory.begin(), clock.memory.begin() + 7)), "35331801280918");
  CHECK_STR(rig.udp("dsv", "value=2024-1-2T3:4:5Z"), "2024-1-2T03:04:05Z");
  for (const char* bad : {"T Z", "2024-13-01T00:00:00Z", "2024-01-01T24:00:00Z", "1999-01-01T00:00:00Z",
                          "2024-01-01T00:00:00Zz", "2024-01-01T00:00Z"}) {
    CHECK_STR(rig.udp("dsv", std::string("value=") + bad), "");
  }
  CHECK_STR(rig.udp("dsv"), "2024-1-2T03:04:05Z");
  // setting it needs a signature, reading it does not
  FakeAuthStore no_key;
  rig.dispatcher.auth().begin(no_key, "a0b1c2d3e4f5");
  CHECK_STR(rig.udp("dsv", "value=2020-01-01T00:00:00Z"), "Refused: this device has no key yet");
  CHECK_STR(rig.udp("dsv"), "2024-1-2T03:04:05Z");
  clock.set(0, {0x80});  // stopped, which is the state after the first power on
  CHECK_STR(rig.udp("dsv"), "2024-1-2T03:04:00Z");
}

void test_ads1115() {
  Rig rig("[ADS1115 ads]\nprefix = ad\n");
  FakeAds1115& adc = rig.breadboard->ads1115;
  adc.channels = {0x0000, 0x7fff, 0x8000, 0xffff};
  CHECK_EQ(rig.load(), LANOT_OK);
  CHECK_STR(rig.udp("adv"), "0 32767 -32768 -1");
  // single-ended channels 0 to 3, 4.096 V, single conversion, 128 per second, comparator off
  CHECK(adc.configs == std::vector<uint16_t>({0xc383, 0xd383, 0xe383, 0xf383}));
  CHECK_STR(rig.udp("adv", "channel=1"), "32767");
  CHECK_STR(rig.udp("adv", "channel=3"), "-1");
  CHECK_STR(rig.udp("adv", "channel=4"), "");
}

void test_bmp280() {
  Rig rig("[Bmp280 bmp280]\nprefix = bm\n");
  ByteRegisters& sensor = rig.breadboard->bmp280;
  CHECK_EQ(rig.load(), LANOT_OK);
  CHECK_EQ(static_cast<int>(sensor.memory[0xf4]), 0x2f);
  CHECK_EQ(static_cast<int>(sensor.memory[0xf5]), 0x0c);
  // chapter 8.2; the floating point formula in 8.1 gives 100653.26 for the same numbers
  CHECK_STR(rig.udp("bmv").substr(0, 24), "25.080000 100656.000000 ");
  const double altitude = strtod(rig.udp("bmv").substr(24).c_str(), nullptr);
  CHECK(altitude > 55.8 && altitude < 55.9);  // about 8.3 m for each hPa near sea level
  Rig other("[Bmp280 bmp280]\n");
  other.breadboard->bmp280.set(0xd0, {0x55});  // BMP180
  CHECK_EQ(other.load(), LANOT_OK);
  CHECK_EQ(other.modules.status(0), LANOT_ERR_NO_RESPONSE);
}

void test_hdc1080() {
  Rig rig("[Hdc1080 hdc1080]\nprefix = hd\n");
  WideRegisters& sensor = rig.breadboard->hdc1080;
  CHECK_EQ(rig.load(), LANOT_OK);
  CHECK_STR(hex(sensor.registers[2]), "1000");
  CHECK_STR(rig.udp("hdv"), "24.453125 50.000000");
  sensor.registers[0] = {0, 0};
  sensor.registers[1] = {0, 0};
  CHECK_STR(rig.udp("hdv"), "-40.000000 0.000000");
  Rig other("[Hdc1080 hdc1080]\n");
  other.breadboard->hdc1080.registers[0xff] = {0x39, 0x9f};  // the reset value of an INA219
  CHECK_EQ(other.load(), LANOT_OK);
  CHECK_EQ(other.modules.status(0), LANOT_ERR_NO_RESPONSE);
}

void test_ccs811() {
  Rig rig("[Ccs811 ccs811]\nprefix = cc\n");
  WideRegisters& sensor = rig.breadboard->ccs811;
  CHECK_EQ(rig.load(), LANOT_OK);
  CHECK_STR(hex(sensor.registers[1]), "18");
  CHECK_STR(rig.udp("ccv"), "None");
  sensor.registers[0] = {0x98};
  sensor.registers[2] = {0x01, 0x90, 0x00, 0x2a};
  CHECK_STR(rig.udp("ccv"), "400 42");
  Rig empty("[Ccs811 ccs811]\n");
  empty.breadboard->ccs811.registers[0] = {0x00};
  CHECK_EQ(empty.load(), LANOT_ERR_INVALID_STATE);
}

void test_nano() {
  Rig rig("[NanoI2C nano]\nprefix = na\n");
  FakeTalker& nano = rig.breadboard->nano;
  CHECK_EQ(rig.load(), LANOT_OK);
  const auto told = [&] {
    std::string text;
    for (const Bytes& data : nano.written) text += "[" + std::string(data.begin(), data.end()) + "]";
    nano.written.clear();
    return text;
  };
  CHECK_STR(rig.udp("nado"), "");
  CHECK_STR(rig.udp("nado", "pin=7&value=0"), "");
  CHECK_STR(told(), "[DO 4 1][DO 7 0]");
  nano.answers = {{1}, {0}, {255}};
  CHECK_STR(rig.udp("nadi"), "True");
  CHECK_STR(rig.udp("nadi", "pin=11"), "False");
  CHECK_STR(rig.udp("nadi"), "False");
  CHECK_STR(rig.udp("nadi", "pin=12"), "");
  CHECK_STR(told(), "[DI 4][DI 11][DI 4]");

  const auto bytes = [](const char* text) { return Bytes(text, text + 9); };
  nano.answers = {bytes("NEC ff 20")};
  CHECK_STR(rig.udp("naii"), "b'NEC' b'ff' b'20'");
  CHECK_STR(told(), "");
  nano.answers = {Bytes(9, 0xff), bytes("1 2'\\ \n\xff\x01")};
  CHECK_STR(rig.udp("naii"), "b'1' b\"2'\\\\\" b'\\n\\xff\\x01'");
  CHECK_STR(told(), "[RECV]");
  nano.answers = {Bytes(9, 0xff), Bytes(9, 0)};
  CHECK_STR(rig.udp("naii"), "None None None");
  told();
  rig.udp("naio");
  CHECK_STR(told(), "");
  rig.udp("naio", "device=NEC&code=255");
  rig.udp("naio", "device=SONY&code=2704&bitlength=12");
  rig.udp("naio", "device=a-name-that-is-much-too-long-for-it&code=1");
  CHECK_STR(told(), "[NEC ff 20][SONY a90 12]");
}

void test_neopixel() {
  Rig rig("[NeoPixel neopixel]\nprefix = p\npin = gpio4\ncount = 3\n");
  CHECK_EQ(rig.load(), LANOT_OK);
  CHECK_STR(hex(rig.hal.pixels[4]), "000000000000000000");
  CHECK_STR(rig.udp("psp", "pixel=2&r=1&g=2&b=3"), "");
  CHECK_STR(hex(rig.hal.pixels[4]), "000000000000020103");
  CHECK_STR(rig.udp("ps", "pixel=0&r=255&g=128&b=64"), "");
  CHECK_STR(hex(rig.hal.pixels[4]), "000000000000020103");
  CHECK_STR(rig.udp("pwr"), "");
  CHECK_STR(hex(rig.hal.pixels[4]), "80ff40000000020103");
  rig.udp("psp", "pixel=3&r=1");
  rig.udp("psp", "pixel=0&r=256");
  CHECK_STR(hex(rig.hal.pixels[4]), "80ff40000000020103");
}

void test_max7219() {
  Rig rig("[MAX7219 max]\nprefix = ma\ncount = 2\n");
  // reads the pins as the chips do
  std::vector<std::string> frames;
  std::vector<bool> bits;
  rig.hal.on_write = [&](int gpio, bool level) {
    if (gpio == 19 && !level) bits.clear();
    if (gpio == 18 && level) bits.push_back(rig.hal.levels[23]);
    if (gpio == 19 && level && !bits.empty()) {
      Bytes data(bits.size() / 8);
      for (size_t i = 0; i < bits.size(); ++i) data[i / 8] = static_cast<uint8_t>(data[i / 8] << 1 | (bits[i] ? 1 : 0));
      CHECK_EQ(bits.size(), 32u);
      frames.push_back(hex(data));
      bits.clear();
    }
  };
  CHECK_EQ(rig.load(), LANOT_OK);
  CHECK_EQ(frames.size(), 14u);
  const char* const setup[] = {"0c000c00", "0f000f00", "0b070b07", "09000900", "0c010c01", "0a000a00"};
  for (size_t i = 0; i < 6; ++i) CHECK_STR(frames.at(i), setup[i]);
  frames.clear();
  // "!" in the second chip: rows 0 to 6 of the font, the highest bit to the left
  CHECK_STR(rig.udp("mat", "text=!&x=8"), "!");
  const char* const dark[] = {"01000118", "0200023c", "0300033c", "04000418", "05000518", "06000600", "07000718", "08000800"};
  CHECK_EQ(frames.size(), 8u);
  for (size_t i = 0; i < 8; ++i) CHECK_STR(frames.at(i), dark[i]);
  frames.clear();
  CHECK_STR(rig.udp("mat", "text=!&x=8&value=0"), "!");
  CHECK_STR(frames.at(0), "01ff01e7");
  frames.clear();
  CHECK_STR(rig.udp("mab", "value=15"), "15");
  CHECK_STR(rig.udp("mab", "value=16"), "");
  CHECK_STR(rig.udp("mab"), "0");
  CHECK_EQ(frames.size(), 2u);
  CHECK_STR(frames.at(0), "0a0f0a0f");
}

// Nothing connected at the start is not an error, and `rescan` finds what comes later.
void test_plug_in() {
  const char text[] =
      "[SSD1306 ssd]\nprefix = ss\n[DS1307 ds1307]\nprefix = ds\n[Ccs811 ccs811]\nprefix = cc\n[ADS1115 ads]\n"
      "prefix = ad\n[NanoI2C nano]\nprefix = na\n[Bmp280 bmp280]\nprefix = bm\n[Hdc1080 hdc1080]\nprefix = hd\n"
      "[Dht11 dht11]\nprefix = d\npin = gpio4\n[Ds18x20 dsb]\nprefix = s\npin = gpio5\n";
  Rig rig(text, false);
  CHECK_EQ(rig.load(), LANOT_OK);
  CHECK_EQ(platform.logged.size(), 9u);
  CHECK_STR(rig.udp("cap"), "");
  {
    const Breadboard breadboard(rig.hal);
    rig.udp("rescan");
    CHECK_STR(rig.udp("cap"), "sst dsv ccv adv nadi nado naii naio bmv hdv dh dm dt dv sv");
    rig.hal.i2c.erase({0, 0x48});
    rig.udp("rescan");
    CHECK_STR(rig.udp("cap"), "sst dsv ccv nadi nado naii naio bmv hdv dh dm dt dv sv");
    rig.hal.stuck = true;  // every command gives up, and nothing crashes
    for (const char* command : {"sst", "dsv", "ccv", "nadi", "nado", "naii", "bmv", "hdv"}) CHECK_STR(rig.udp(command), "");
    CHECK_STR(rig.udp("dv"), "timeout");
    CHECK_STR(rig.udp("sv"), "timeout");
    rig.hal.stuck = false;
    rig.hal.i2c.clear();
    rig.hal.onewire.clear();
    rig.hal.pulses.clear();
  }
  CHECK_EQ(platform.locked, 0);
}

}  // namespace

int main() {
  FakeHal hal;
  core_init(&platform, &hal);
  CHECK_EQ(lanot_drivers_register(), LANOT_OK);
  test_format();
  test_ssd1306();
  test_dht();
  test_ds18x20();
  test_ds1307();
  test_ads1115();
  test_bmp280();
  test_hdc1080();
  test_ccs811();
  test_nano();
  test_neopixel();
  test_max7219();
  test_plug_in();
  return check::report();
}
