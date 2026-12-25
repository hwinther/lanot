// Compares the drivers with the MicroPython ones, using the file written by dump_drivers.py: sets up the same devices,
// replays every request, and compares the answers and what the devices were told.
//
//   golden_drivers_test <golden file>
#include <cstring>
#include <fstream>
#include <sstream>

#include "check.hpp"
#include "fake_devices.hpp"
#include "golden.hpp"
#include "lanot/lanot_drivers.h"

using namespace prometheus;

namespace {

// Where the drivers are different on purpose, or the Python version has a mistake. Each has to occur exactly once.
struct Difference {
  const char* line;
  const char* python;
  const char* cpp;
  int seen;
};
Difference differences[] = {
    // An impossible date is refused, instead of written to the clock
    {"udp dsv\\rvalue=2024-13-01T00:00:00Z\\n", "2024-13-1T00:00:00Z\\r\\n", "", 0},
    {"registers 68 00 7", "00000001011324", "05040301020124", 0},
    // A wrong checksum raises an exception in Python, which leaves the wrong value to be read by the next command
    {"udp dv\\r\\n", "", "timeout\\r\\n", 0},
    {"udp dt\\r\\n", "21\\r\\n", "20\\r\\n", 0},
    // -1 is the last LED in Python. Here it is refused, so only the `write` that follows is seen.
    {"pixels", "00090080ff40070000 00090080ff40070000", "00090080ff40020103", 0},
};

Bytes from_hex(const std::string& text) {
  Bytes data;
  for (size_t i = 0; i + 1 < text.size(); i += 2) {
    data.push_back(static_cast<uint8_t>(strtol(text.substr(i, 2).c_str(), nullptr, 16)));
  }
  return data;
}

std::string to_hex(const Bytes& data) {
  std::string text;
  for (const uint8_t byte : data) {
    char digits[3];
    snprintf(digits, sizeof digits, "%02x", byte);
    text += digits;
  }
  return text;
}

std::string join(std::vector<Bytes>& chunks) {
  std::string text;
  for (const Bytes& chunk : chunks) text += (text.empty() ? "" : " ") + to_hex(chunk);
  chunks.clear();
  return text;
}

std::vector<Bytes> split(const std::string& text) {
  std::vector<Bytes> chunks;
  std::istringstream words(text);
  std::string word;
  while (words >> word) chunks.push_back(from_hex(word));
  return chunks;
}

// What an SSD1306 ends up with: all settings, and the last window and picture. The Python library sends every command by
// itself, and an empty picture before the first one; this driver sends the commands together.
std::string display(const std::vector<Bytes>& chunks) {
  Bytes settings;
  Bytes commands;
  std::string picture;
  for (const Bytes& chunk : chunks) {
    if (chunk.at(0) == 0x80 || chunk.at(0) == 0x00) {
      commands.insert(commands.end(), chunk.begin() + 1, chunk.end());
      continue;
    }
    CHECK_EQ(static_cast<int>(chunk[0]), 0x40);
    CHECK(commands.size() >= 6);
    const auto window = commands.end() - std::min<std::ptrdiff_t>(6, static_cast<std::ptrdiff_t>(commands.size()));
    settings.insert(settings.end(), commands.begin(), window);
    picture = to_hex(Bytes(window, commands.end())) + " " + to_hex(chunk);
    commands.clear();
  }
  CHECK(commands.empty());
  return to_hex(settings) + " " + picture;
}

// Without the three bits for the samples per second: 8 in Python, 128 here.
std::string conversions(const std::vector<Bytes>& chunks) {
  std::string text;
  for (Bytes chunk : chunks) {
    chunk.at(2) &= 0x1f;
    text += to_hex(chunk) + " ";
  }
  return text;
}

const char kConfig[] =
    "[SSD1306 ssd]\nprefix = ss\n[DS1307 ds1307]\nprefix = ds\n[Ccs811 ccs811]\nprefix = cc\n[ADS1115 ads]\nprefix = ad\n"
    "[NanoI2C nano]\nprefix = na\n[Hdc1080 hdc1080]\nprefix = hd\n[Ds18x20 dsb]\nprefix = s\npin = gpio5\n"
    "[Dht11 dht11]\nprefix = d\npin = gpio12\n[MAX7219 max]\nprefix = ma\n[NeoPixel neopixel]\nprefix = p\npin = gpio2\n"
    "count = 3\n[Dht22 dht22]\nprefix = e\npin = gpio13\n";

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  std::ifstream file(argv[1]);
  if (!file) {
    printf("cannot open %s\n", argv[1]);
    return 2;
  }

  FakePlatform platform;
  FakeHal hal;
  core_init(&platform, &hal);
  CHECK_EQ(lanot_drivers_register(), LANOT_OK);
  Breadboard breadboard(hal);
  hal.i2c.erase({0, 0x76});  // not compared
  std::vector<Bytes> spi;
  std::vector<bool> bits;
  hal.on_write = [&](int gpio, bool level) {
    if (gpio == 18 && level) bits.push_back(hal.levels[23]);
    if (gpio != 19) return;
    if (level && !bits.empty()) {
      CHECK_EQ(bits.size() % 8, 0u);
      Bytes data((bits.size() + 7) / 8);
      for (size_t i = 0; i < bits.size(); ++i) data[i / 8] = static_cast<uint8_t>(data[i / 8] << 1 | (bits[i] ? 1 : 0));
      spi.push_back(data);
    }
    bits.clear();
  };

  DeviceConfig config;
  CHECK_EQ(config.parse(kConfig, strlen(kConfig), nullptr), LANOT_OK);
  const BoardPin pins[] = {{"i2c0.sda", 21}, {"i2c0.scl", 22}, {"spi0.sck", 18}, {"spi0.mosi", 23}, {"spi0.cs", 19}};
  BoardProfile board;
  CHECK_EQ(board.load("test", pins, 5), LANOT_OK);
  Node root("Drivers");
  ModuleManager modules(root);
  Dispatcher dispatcher(root, platform);
  open_commands(dispatcher);
  JsonApi api(dispatcher);
  FrameParser parser;

  const std::map<int, ByteRegisters*> byte_devices = {{0x68, &breadboard.ds1307}};
  const std::map<int, WideRegisters*> wide_devices = {{0x5a, &breadboard.ccs811}, {0x40, &breadboard.hdc1080}};
  int compared = 0;
  std::string line;
  while (std::getline(file, line)) {
    std::istringstream words(line);
    std::string kind;
    words >> kind;
    std::vector<std::string> rest;
    for (std::string word; words >> word;) rest.push_back(word);
    const auto number = [&](size_t index) { return static_cast<int>(strtol(rest.at(index).c_str(), nullptr, 16)); };

    if (kind == "byte") {
      byte_devices.at(number(0))->set(static_cast<uint8_t>(number(1)), from_hex(rest.at(2)));
    } else if (kind == "wide") {
      wide_devices.at(number(0))->registers[static_cast<uint8_t>(number(1))] = from_hex(rest.at(2));
    } else if (kind == "ads") {
      for (size_t i = 0; i < 4; ++i) breadboard.ads1115.channels[i] = static_cast<uint16_t>(number(i));
      breadboard.ads1115.configs.clear();
    } else if (kind == "nano") {
      breadboard.nano.answers.push_back(from_hex(rest.at(0)));
    } else if (kind == "thermometers") {
      breadboard.thermometers.devices.clear();
      for (const std::string& device : rest) {
        breadboard.thermometers.add(from_hex(device.substr(0, 14)), from_hex(device.substr(15)));
      }
    } else if (kind == "dht11" || kind == "dht22") {
      hal.pulses[kind == "dht11" ? 12 : 13] = rest.empty() ? std::vector<uint16_t>() : dht_pulses(from_hex(rest[0]));
    } else if (kind == "build") {
      CHECK_EQ(modules.load(config, board), LANOT_OK);
      for (size_t i = 0; i < config.module_count(); ++i) CHECK_EQ(modules.status(i), LANOT_OK);
      hal.pixels_written.clear();  // the LEDs are switched off at the start, which Python does not do
    } else {
      std::string expected;
      CHECK(static_cast<bool>(std::getline(file, expected)));
      expected = expected.size() > 4 ? expected.substr(4) : "";
      std::string actual;
      const std::string input = line.size() > kind.size() ? unescape(line.substr(kind.size() + 1)) : "";
      if (kind == "udp") {
        actual = escape(send_datagram(dispatcher, parser, input));
      } else if (kind == "http") {
        actual = escape(run_http(api, input));
      } else if (kind == "spi") {
        actual = join(spi);
      } else if (kind == "pixels") {
        actual = join(hal.pixels_written);
      } else if (kind == "registers") {
        const auto start = byte_devices.at(number(0))->memory.begin() + number(1);
        actual = to_hex(Bytes(start, start + number(2)));
      } else if (kind == "written" && number(0) == 0x08) {
        actual = join(breadboard.nano.written);
      } else if (kind == "written" && number(0) == 0x48) {
        std::vector<Bytes> chunks;
        for (const uint16_t value : breadboard.ads1115.configs) {
          chunks.push_back({1, static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value)});
        }
        actual = conversions(chunks);
        expected = conversions(split(expected));
      } else if (kind == "written" && number(0) == 0x3c) {
        actual = display(breadboard.ssd1306.written);
        expected = display(split(expected));
        breadboard.ssd1306.written.clear();
      } else {
        check::that(false, argv[1], 0, "unknown line: " + line);
        continue;
      }
      ++compared;
      for (Difference& difference : differences) {
        if (line != difference.line || expected != difference.python) continue;
        ++difference.seen;
        expected = difference.cpp;
        break;
      }
      check::that(actual == expected, argv[1], compared, line + "\n    C++      " + actual + "\n    expected " + expected);
    }
  }
  for (const Difference& difference : differences) CHECK_EQ(difference.seen, 1);
  CHECK(compared > 0);
  CHECK_EQ(platform.locked, 0);
  printf("%d comparisons with Python, %zu of them different on purpose\n", compared,
         sizeof differences / sizeof differences[0]);
  return check::report();
}
