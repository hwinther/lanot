// LocalEvents on fake devices: what the display shows and when, devices that come and go, and how long others have to wait
// for the core. The time on the buses is that of timed_hal.hpp.
#include <cstring>
#include <memory>

#include "check.hpp"
#include "display_text.hpp"
#include "fake_devices.hpp"
#include "lanot/lanot_drivers.h"
#include "prometheus/local_events.hpp"
#include "prometheus/qr.hpp"
#include "timed_hal.hpp"

using namespace prometheus;

namespace {

// Remembers the longest time that somebody has held the lock.
class TimedPlatform : public FakePlatform {
 public:
  TimedHal* hal = nullptr;
  uint64_t longest_us = 0;

  void lock() override {
    FakePlatform::lock();
    CHECK_EQ(locked, 1);
    since_ = hal->elapsed_us;
  }
  void unlock() override {
    const uint64_t held = hal->elapsed_us - since_;
    if (held > longest_us) longest_us = held;
    FakePlatform::unlock();
  }

 private:
  uint64_t since_ = 0;
};

const char kConfig[] = R"(
[SSD1306 ssd]
prefix = ss
[DS1307 ds1307]
prefix = ds
[Ccs811 ccs811]
prefix = cc
[Bmp280 bmp280]
prefix = bm
[Dht11 dht11]
prefix = d
pin = gpio27
[Ds18x20 dsb]
prefix = s
pin = gpio26
[LocalEvents events]
interval = 60
)";

class Rig {
 public:
  explicit Rig(const std::string& text = kConfig, bool connected = true) : board_(hal), modules(root), dispatcher(root, platform) {
    platform.hal = &hal;
    core_init(&platform, &hal);
    devices = hal.i2c;
    board_.ds1307.set(0, {0x35, 0x33, 0x18, 0x01, 0x28, 0x09, 0x18});
    board_.ccs811.registers[0x00] = {0x98};
    board_.ccs811.registers[0x02] = {0x01, 0x90, 0x00, 0x07};
    set_dht({40, 0, 23, 0, 63});
    if (!connected) disconnect();
    CHECK_EQ(config.parse(text.data(), text.size(), nullptr), LANOT_OK);
    const BoardPin pins[] = {{"i2c0.sda", 21}, {"i2c0.scl", 22}};
    CHECK_EQ(board.load("test", pins, 2), LANOT_OK);
    result = modules.load(config, board);
    platform.logged.clear();
    platform.longest_us = 0;
    events = std::make_unique<LocalEvents>(platform, root, local_events_interval());
  }

  void set_dht(const Bytes& data) {
    for (auto& entry : hal.pulses) entry.second = dht_pulses(data);
  }
  void disconnect() {
    hal.i2c.clear();
    hal.pulses.clear();
    lines = hal.onewire;
    hal.onewire.clear();
  }
  void rescan() { command("rescan\r"); }
  std::string command(const std::string& text) {
    std::string reply = send_datagram(dispatcher, parser, text + "\n");
    if (reply.size() >= 2) reply.resize(reply.size() - 2);
    return reply;
  }

  uint32_t step() {
    const uint32_t pause = events->step();
    CHECK(pause > 0);
    CHECK_EQ(platform.locked, 0);
    hal.elapsed_us += pause * 1000ull;
    return pause;
  }
  void run_for(uint32_t milliseconds) {
    const uint64_t end = hal.elapsed_us + milliseconds * 1000ull;
    while (hal.elapsed_us < end) step();
  }
  std::string shown(int x, int y) { return text_at(last_picture(board_.ssd1306), x, y); }
  Bytes picture() { return last_picture(board_.ssd1306); }
  size_t pictures() { return picture_count(board_.ssd1306); }
  Breadboard& breadboard() { return board_; }

  TimedPlatform platform;
  TimedHal hal;
  std::map<std::pair<int, int>, FakeI2cDevice*> devices;
  std::map<int, FakeOneWire*> lines;

 private:
  Breadboard board_;

 public:
  DeviceConfig config;
  BoardProfile board;
  Node root{"NodeTest"};
  ModuleManager modules;
  Dispatcher dispatcher;
  FrameParser parser;
  lanot_err_t result = LANOT_OK;
  std::unique_ptr<LocalEvents> events;
};

void test_picture() {
  Rig rig;
  CHECK_EQ(rig.result, LANOT_OK);
  CHECK_EQ(local_events_interval(), 60000u);
  CHECK_STR(rig.shown(0, 0), "init");  // from the driver
  rig.step();
  CHECK_STR(rig.shown(0, 0), "v: 1.2.3");
  rig.run_for(2500);
  CHECK_STR(rig.shown(0, 0), "v: 1.2.3");
  rig.run_for(2000);
  CHECK_STR(rig.shown(0, 0), "eCO2 ppm 400");
  CHECK_STR(rig.shown(0, 10), "TVOC ppb 7");
  CHECK_STR(rig.shown(0, 20), "temp 25.08");
  CHECK_STR(rig.shown(0, 30), "pres 100656");
  CHECK_STR(rig.shown(0, 40), "alt 55  18:33:35");
  CHECK_STR(rig.shown(0, 50).substr(0, 7), "23C 40%");
  CHECK_STR(rig.shown(60, 50), "25.0625");

  // Not again until the interval has passed, and then with new values
  const size_t pictures = rig.pictures();
  rig.set_dht({41, 0, 24, 0, 65});
  rig.run_for(54000);
  CHECK_EQ(rig.pictures(), pictures);
  CHECK_STR(rig.command("sst\rtext=Hello"), "Hello");
  CHECK_STR(rig.shown(0, 0), "Hello");
  rig.run_for(6000);
  CHECK_EQ(rig.pictures(), pictures + 2);
  CHECK_STR(rig.shown(0, 50).substr(0, 7), "24C 41%");
  CHECK_EQ(rig.platform.logged.size(), 0u);
}

// How long a command can have to wait. The numbers are what the pull request and the README report.
void test_lock() {
  Rig rig;
  rig.run_for(130000);
  printf("longest lock of LocalEvents: %.1f ms\n", rig.platform.longest_us / 1000.0);
  CHECK(rig.platform.longest_us < 30000);
  // The time that the thermometers need is not part of it, as it is for the command
  rig.platform.longest_us = 0;
  CHECK_STR(rig.command("sv\r"), "25.0625");
  printf("longest lock of the command sv: %.1f ms\n", rig.platform.longest_us / 1000.0);
  CHECK(rig.platform.longest_us > 750000);

  // A bus that is held low gives up after the timeouts of the core
  rig.platform.longest_us = 0;
  rig.hal.stuck = true;
  rig.run_for(130000);
  printf("longest lock of LocalEvents with stuck buses: %.1f ms\n", rig.platform.longest_us / 1000.0);
  CHECK(rig.platform.longest_us < 100000);
}

// Clients use the thermometers and `rescan` runs between any two steps.
void test_interleaved() {
  for (int when = 0; when < 12; ++when) {
    Rig rig;
    rig.run_for(3500);
    rig.run_for(55000);
    // to just before the next update
    const size_t pictures = rig.pictures();
    while (rig.step() != 10) {
    }
    for (int i = 0; i < when; ++i) rig.step();
    CHECK_STR(rig.command("sv\r"), "25.0625");
    rig.rescan();
    rig.run_for(5000);
    CHECK(rig.pictures() > pictures);
    CHECK_STR(rig.shown(60, 50), "25.0625");
  }
}

void test_come_and_go() {
  // Everything disappears between any two steps, and comes back
  for (int when = 0; when < 12; ++when) {
    Rig rig;
    rig.run_for(2900);
    for (int i = 0; i < when; ++i) rig.step();
    rig.disconnect();
    rig.rescan();
    CHECK(rig.command("cap\r").compare(0, 3, "sst") != 0);
    rig.run_for(3000);  // a DHT is not asked again right after a measurement
    rig.rescan();
    CHECK_STR(rig.command("cap\r"), "");
    const size_t pictures = rig.pictures();
    rig.run_for(200000);
    CHECK_EQ(rig.pictures(), pictures);

    // The display alone: the version, since there are no values. Within two seconds, not after the interval
    rig.hal.i2c[{0, 0x3c}] = rig.devices[{0, 0x3c}];
    rig.rescan();
    rig.run_for(2000);
    CHECK_STR(rig.shown(0, 0), "v: 1.2.3");
    CHECK_STR(rig.shown(0, 50), "");
    // One more
    rig.hal.i2c[{0, 0x68}] = rig.devices[{0, 0x68}];
    rig.rescan();
    rig.run_for(2000);
    CHECK_STR(rig.shown(0, 0), "");
    CHECK_STR(rig.shown(0, 40), "18:33:35");
  }
}

// Without `rescan`, the nodes are there and the devices are not.
void test_errors() {
  Rig rig;
  rig.run_for(5000);
  // The sensors one by one
  rig.hal.i2c.erase({0, 0x76});
  rig.hal.onewire.clear();
  rig.breadboard().ccs811.registers[0x00] = {0x90};  // nothing new
  rig.set_dht({41, 0, 24, 0, 66});                   // wrong checksum
  rig.run_for(65000);
  CHECK_STR(rig.shown(0, 0), "");
  CHECK_STR(rig.shown(0, 20), "");
  CHECK_STR(rig.shown(0, 40), "18:33:35");
  CHECK_STR(rig.shown(0, 50).substr(0, 7), "       ");
  CHECK_STR(rig.shown(60, 50), "timeout");

  // A DHT that answers the second time
  rig.run_for(50000);
  while (rig.step() != 2000) {  // the CCS811 failed for the first time
  }
  while (rig.step() != 2000) {  // the DHT
  }
  rig.set_dht({41, 0, 24, 0, 65});
  rig.run_for(3000);
  CHECK_STR(rig.shown(0, 50).substr(0, 7), "24C 41%");
  CHECK_EQ(rig.platform.logged.size(), 0u);

  // The display is without power for a while: said once, and set up again when it answers
  rig.hal.i2c.erase({0, 0x3c});
  rig.run_for(200000);
  CHECK_EQ(rig.platform.logged.size(), 1u);
  FakeTalker& display = rig.breadboard().ssd1306;
  display.written.clear();
  rig.hal.i2c[{0, 0x3c}] = &display;
  rig.run_for(70000);
  CHECK_EQ(rig.platform.logged.size(), 2u);
  CHECK(display.written.size() >= 3 && display.written[0].size() > 20 && display.written[0][1] == 0xae);
  CHECK_STR(rig.shown(0, 40), "18:33:35");
  // Only the first time
  display.written.clear();
  rig.run_for(65000);
  CHECK(!display.written.empty() && display.written[0].size() < 20);
}

void test_dht22() {
  std::string text = kConfig;
  text.replace(text.find("Dht11 dht11"), 11, "Dht22 dht22");
  Rig rig(text);
  rig.set_dht({0x03, 0xe8, 0x80, 0x65, 0xd0});  // 100.0% and -10.1 degrees
  rig.run_for(5000);
  CHECK_STR(rig.shown(0, 50).substr(0, 9), "-10C 100%");
  CHECK_STR(rig.shown(76, 50), "25.062");  // moved to the right, where the last digit is cut off
}

void test_config() {
  const auto interval = [](const std::string& section) {
    const Rig rig(section);
    return std::make_pair(rig.result, local_events_interval());
  };
  const auto check = [&](const std::string& section, lanot_err_t error, uint32_t milliseconds) {
    register_local_events();  // forgets the last one, and the module is already there
    const auto actual = interval(section);
    CHECK_EQ(actual.first, error);
    CHECK_EQ(actual.second, milliseconds);
  };
  check("[SSD1306 ssd]\nprefix = ss\n", LANOT_OK, 0u);
  check("[LocalEvents events]\n", LANOT_OK, 300000u);
  check("[LocalEvents events]\ninterval = 5\n", LANOT_OK, 5000u);
  check("[LocalEvents events]\ninterval = 86400\n", LANOT_OK, 86400000u);
  check("[LocalEvents events]\nenabled = false\ninterval = 5\n", LANOT_OK, 0u);
  check("[LocalEvents events]\ninterval = 4\n", LANOT_ERR_INVALID_ARG, 0u);
  check("[LocalEvents events]\ninterval = 86401\n", LANOT_ERR_INVALID_ARG, 0u);
  check("[LocalEvents events]\ninterval = often\n", LANOT_ERR_INVALID_ARG, 0u);
}

bool g_setup_open = false;
SetupNetwork g_setup = {};

bool fake_setup(SetupNetwork* out) {
  if (g_setup_open) *out = g_setup;
  return g_setup_open;
}

void open_setup(const char* name) {
  g_setup = {};
  snprintf(g_setup.name, sizeof g_setup.name, "%s", name);
  strcpy(g_setup.password, "examplepass2");
  strcpy(g_setup.address, "192.168.4.1:8080");
  g_setup_open = true;
}

class SetupRig : public Rig {
 public:
  explicit SetupRig(const std::string& text = kConfig, bool connected = true) : Rig(text, connected) {
    events = std::make_unique<LocalEvents>(platform, root, local_events_interval(), fake_setup);
  }
  ~SetupRig() { g_setup_open = false; }
  bool text_shown() { return shown(0, 40) == "examplepass2"; }
  bool code_shown() { return shown(80, 40) == "exampl" && shown(80, 50) == "epass2"; }
  bool password_shown() { return text_shown() || code_shown(); }
};

// The picture has a code for this text, dark on light, with `scale` pixels per module and a quiet zone of this many pixels.
void check_code(const Bytes& picture, const std::string& text, int scale, int left, int top) {
  QrCode code;
  CHECK(code.encode(text.data(), text.size()));
  CHECK_EQ(picture.size(), 1024u);
  if (picture.size() != 1024) return;
  const int width = code.size() * scale + 2 * left;
  const int height = code.size() * scale + 2 * top;
  const int first = (64 - height) / 2;
  int wrong = 0;
  for (int y = 0; y < 64; ++y) {
    for (int x = 0; x < 80; ++x) {
      const bool lit = (picture[static_cast<size_t>(y / 8 * 128 + x)] >> (y % 8) & 1) != 0;
      bool expected = x < width && y >= first && y < first + height;
      const int column = x - left;
      const int row = y - first - top;
      if (column >= 0 && row >= 0 && code.dark(column / scale, row / scale)) expected = false;
      wrong += lit == expected ? 0 : 1;
    }
  }
  CHECK_EQ(wrong, 0);
}

std::string network_text(const std::string& name, const std::string& password) {
  SetupNetwork network = {};
  snprintf(network.name, sizeof network.name, "%s", name.c_str());
  snprintf(network.password, sizeof network.password, "%s", password.c_str());
  char text[128];
  const size_t length = setup_network_text(network, text, sizeof text);
  CHECK_EQ(strlen(text), length);
  char small[128];
  CHECK_EQ(setup_network_text(network, small, length), 0u);  // no room for the zero
  CHECK_EQ(setup_network_text(network, small, length + 1), length);
  return text;
}

void test_setup_network_text() {
  CHECK_STR(network_text("nodetest-0abcde", "examplepass2"), "WIFI:T:WPA;S:nodetest-0abcde;P:examplepass2;;");
  CHECK_STR(network_text("a\\b;c,d:e\"f g'h", "a;b:c"), "WIFI:T:WPA;S:a\\\\b\\;c\\,d\\:e\\\"f g'h;P:a\\;b\\:c;;");
  // Nothing can be longer
  CHECK_EQ(network_text(std::string(32, ';'), std::string(16, ';')).size(), 114u);
}

void test_setup() {
  SetupRig rig;
  rig.run_for(5000);
  CHECK_STR(rig.shown(0, 20), "temp 25.08");
  open_setup("nodetest-0abcde");
  rig.run_for(1100);
  check_code(rig.picture(), "WIFI:T:WPA;S:nodetest-0abcde;P:examplepass2;;", 2, 8, 3);
  CHECK_STR(rig.shown(80, 0), "Scan,");
  CHECK_STR(rig.shown(80, 10), "or use");
  CHECK_STR(rig.shown(80, 20), "pass-");
  CHECK_STR(rig.shown(80, 30), "word:");
  CHECK(rig.code_shown());
  // Then the text, and the code again
  rig.run_for(8000);
  CHECK(rig.code_shown());
  rig.run_for(2000);
  CHECK_STR(rig.shown(0, 0), "WiFi setup:");
  CHECK_STR(rig.shown(0, 10), "nodetest-0abcde");
  CHECK_STR(rig.shown(0, 20), "");
  CHECK_STR(rig.shown(0, 30), "Password:");
  CHECK_STR(rig.shown(0, 40), "examplepass2");
  CHECK_STR(rig.shown(0, 50), "192.168.4.1:8080");
  rig.run_for(8000);
  CHECK(rig.text_shown());
  rig.run_for(2000);
  CHECK(rig.code_shown());

  // It stays, without sensor values in between, and comes back after a text from a client
  rig.run_for(200000);
  CHECK(rig.password_shown());
  CHECK_STR(rig.command("sst\rtext=Hello"), "Hello");
  CHECK(!rig.password_shown());
  rig.run_for(11000);
  CHECK(rig.password_shown());
  // `rescan` sets the display up again
  rig.hal.i2c.erase({0, 0x3c});
  rig.rescan();
  rig.run_for(2000);
  rig.hal.i2c[{0, 0x3c}] = rig.devices[{0, 0x3c}];
  rig.rescan();
  CHECK_STR(rig.shown(0, 0), "init");
  rig.run_for(1100);
  CHECK(rig.password_shown());

  // Nobody gets it with a command, and it is not logged
  for (const char* command : {"sst\r", "cap\r", "schema\r", "stats\r", "sysinfo\r"}) {
    CHECK(rig.command(command).find("examplepass2") == std::string::npos);
  }
  CHECK_STR(rig.command("sst\r"), "No text set");
  for (const std::string& message : rig.platform.logged) CHECK(message.find("examplepass2") == std::string::npos);

  // Closed: gone within a second, and then the values
  rig.run_for(11000);
  CHECK(rig.password_shown());
  g_setup_open = false;
  rig.run_for(1100);
  CHECK(!rig.password_shown());
  rig.run_for(5000);
  CHECK_STR(rig.shown(0, 20), "temp 25.08");

  // A name of the longest kind takes two lines
  rig.platform.longest_us = 0;  // `rescan` above took longer
  open_setup("abcdefghijklmnopqrstuvwxy-0abcde");
  rig.run_for(1100);
  CHECK(rig.platform.longest_us < 30000);
  // The modules are half as large then, and there is room for the whole quiet zone
  check_code(rig.picture(), "WIFI:T:WPA;S:abcdefghijklmnopqrstuvwxy-0abcde;P:examplepass2;;", 1, 4, 4);
  CHECK(rig.code_shown());
  rig.run_for(10000);
  CHECK_STR(rig.shown(0, 10), "abcdefghijklmnop");
  CHECK_STR(rig.shown(0, 20), "qrstuvwxy-0abcde");
  CHECK(rig.password_shown());
}

void test_setup_at_start() {
  open_setup("nodetest-0abcde");
  SetupRig rig;
  open_setup("nodetest-0abcde");
  rig.step();
  CHECK(rig.password_shown());
  g_setup_open = false;
  rig.run_for(1100);
  CHECK(!rig.password_shown());
}

// Where there is no room for the code or a part of the password, only the text is shown.
void test_setup_without_code() {
  std::string text = kConfig;
  text.replace(text.find("prefix = ss"), 11, "prefix = ss\nheight = 32");
  SetupRig small(text);
  open_setup("nodetest-0abcde");
  const auto last = [&] { return small.breadboard().ssd1306.written.back(); };
  small.run_for(1100);
  const Bytes first = last();
  CHECK_EQ(first.size(), 513u);
  small.run_for(12000);
  CHECK(last() == first);

  // The longest text that the firmware can make
  SetupRig rig;
  open_setup(";;;;;;;;;;;;;;;;;;;;;;;;;-0abcde");
  rig.run_for(1100);
  std::string name;
  for (int i = 0; i < 25; ++i) name += "\\;";
  check_code(rig.picture(), "WIFI:T:WPA;S:" + name + "-0abcde;P:examplepass2;;", 1, 4, 4);

  // Not half a password
  g_setup_open = false;
  rig.run_for(1100);
  open_setup("nodetest-0abcde");
  strcpy(g_setup.password, "examplepass23");
  rig.run_for(1100);
  CHECK_STR(rig.shown(80, 0), "Scan,");
  CHECK_STR(rig.shown(80, 40), "");
  CHECK_STR(rig.shown(80, 50), "");

  // More than the largest code has room for
  g_setup_open = false;
  rig.run_for(1100);
  open_setup(";;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;;");
  strcpy(g_setup.password, ";;;;;;;;;;;;;;;;");
  for (int i = 0; i < 3; ++i) {
    rig.run_for(10000);
    CHECK_STR(rig.shown(0, 0), "WiFi setup:");
  }
}

// The setup network closes while the display does not answer: the password goes as soon as it does.
void test_setup_errors() {
  SetupRig rig;
  open_setup("nodetest-0abcde");
  rig.run_for(2000);
  CHECK(rig.password_shown());
  FakeTalker& display = rig.breadboard().ssd1306;
  rig.hal.i2c.erase({0, 0x3c});
  g_setup_open = false;
  rig.run_for(30000);
  CHECK(rig.password_shown());  // what the display still has
  CHECK_EQ(rig.platform.logged.size(), 1u);
  rig.hal.i2c[{0, 0x3c}] = &display;
  rig.run_for(1100);
  CHECK(!rig.password_shown());
  rig.run_for(5000);
  CHECK_STR(rig.shown(0, 20), "temp 25.08");

  // Without a display there is nothing to do, and nothing in the log
  SetupRig without(kConfig, false);
  open_setup("nodetest-0abcde");
  without.run_for(200000);
  CHECK_EQ(without.pictures(), 0u);
  CHECK_EQ(without.platform.logged.size(), 0u);
}

// The setup network opens or closes between any two steps of an update.
void test_setup_interleaved() {
  for (int when = 0; when < 12; ++when) {
    SetupRig rig;
    rig.run_for(2900);
    for (int i = 0; i < when; ++i) rig.step();
    open_setup("nodetest-0abcde");
    rig.run_for(6000);
    CHECK(rig.password_shown());
    g_setup_open = false;
    rig.run_for(1100);
    CHECK(!rig.password_shown());
    rig.run_for(5000);
    CHECK_STR(rig.shown(0, 20), "temp 25.08");
  }
}

void test_setup_config() {
  const auto check = [](const std::string& option, lanot_err_t error, bool show) {
    register_local_events();
    const Rig rig("[LocalEvents events]\n" + option);
    CHECK_EQ(rig.result, error);
    CHECK_EQ(local_events_show_setup(), show);
  };
  check("", LANOT_OK, true);
  check("setup = true\n", LANOT_OK, true);
  check("setup = false\n", LANOT_OK, false);
  check("setup = maybe\n", LANOT_ERR_INVALID_ARG, false);
  check("enabled = false\n", LANOT_OK, false);

  // Without a source the display is for the sensors
  Rig rig;
  open_setup("nodetest-0abcde");
  rig.run_for(5000);
  CHECK_STR(rig.shown(0, 20), "temp 25.08");
  g_setup_open = false;
}

// The clock of the chip wraps around after 49 days.
void test_wrap() {
  Rig rig;
  rig.hal.elapsed_us = (0xffffffffull - 30000) * 1000;
  rig.run_for(20000);
  const size_t pictures = rig.pictures();
  rig.run_for(180000);
  CHECK_EQ(rig.pictures(), pictures + 3);
}

}  // namespace

int main() {
  lanot_register_builtin_modules();
  CHECK_EQ(lanot_drivers_register(), LANOT_OK);
  CHECK_EQ(register_local_events(), LANOT_OK);
  test_picture();
  test_lock();
  test_interleaved();
  test_come_and_go();
  test_errors();
  test_dht22();
  test_config();
  test_setup_network_text();
  test_setup();
  test_setup_without_code();
  test_setup_at_start();
  test_setup_errors();
  test_setup_interleaved();
  test_setup_config();
  test_wrap();
  return check::report();
}
