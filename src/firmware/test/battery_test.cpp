// What a sleeping node does from one wake-up to the next, and its configuration. The state machines of the sensors have
// sensor_logic_test. Argument: the folder src/firmware.
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>

#include "check.hpp"
#include "fake_devices.hpp"
#include "fake_low_power.hpp"
#include "prometheus/battery_config.hpp"
#include "prometheus/battery_node.hpp"
#include "prometheus/climate.hpp"

using namespace prometheus;

namespace {

constexpr int64_t kSecond = FakeLowPowerHal::kSecond;
constexpr int kDoor = 0;
constexpr int kPir = 1;
constexpr int kSwitch = 2;
constexpr int kBattery = 6;

const char kBoard[] =
    "board = test\ndoor0 = 0\npir0 = 1\nswitch0 = 2\nbattery0 = 6\ni2c0.sda = 22\ni2c0.scl = 23\nled0 = 15\n";
const char kHeader[] = "device = room-sensor\nroom = office\nheartbeat = 1800\n";
const char kBridge[] = "[Bridge bridge]\naddress = 02:00:00:00:00:01\nchannel = 1\n";
const char kDoorConf[] = "[Contact door]\npin = door0\n";
const char kPirConf[] = "[Motion infra]\npin = pir0\nhold = 60\n";
const char kSwitchConf[] = "[Switch switch]\npin = switch0\nmode = button\n";
const char kBatteryConf[] = "[Battery battery]\npin = battery0\ndivider = 2000\n";
const char kClimateConf[] = "[Hdc1080 hdc1080]\n";

std::string read(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  CHECK(file.good());
  return std::string(std::istreambuf_iterator<char>(file), {});
}

std::string join(const std::vector<std::string>& messages) {
  std::string text;
  for (const std::string& message : messages) text += (text.empty() ? "" : " ") + message;
  return text;
}

// A node in its room. Each wake-up starts with nothing but the retained state, as on the chip.
class Rig {
 public:
  explicit Rig(const std::string& text, const std::string& board_text = kBoard) {
    core_init(&platform, &hal);
    hal.i2c[{0, 0x40}] = &hdc1080;
    hdc1080.registers = {{0x00, {0x64, 0x00}}, {0x01, {0x80, 0x00}}, {0xff, {0x10, 0x50}}};
    CHECK_EQ(device.parse(text.data(), text.size(), nullptr), LANOT_OK);
    CHECK_EQ(board.parse(board_text.data(), board_text.size(), nullptr), LANOT_OK);
    BatteryConfigError error;
    const bool ok = load_battery_config(device, board, kEsp32C6Pins, &config, &error) == LANOT_OK;
    check::that(ok, __FILE__, __LINE__, error.message);
  }

  // One time awake; returns what the bridge got.
  std::string run() {
    room.received.clear();
    room.transmissions = 0;
    room.radio_starts = 0;
    hal.i2c_pins.clear();
    std::unique_ptr<ClimateSensor> climate;
    if (config.climate_section >= 0) {
      climate = std::make_unique<ClimateSensor>(device, static_cast<size_t>(config.climate_section), board);
    }
    BatteryNode node(room, config, state, climate.get());
    plan = node.wake_up();
    CHECK_EQ(platform.locked, 0);
    return join(room.received);
  }
  // Sleeps as the node asked for, and wakes up.
  std::string next() {
    room.deep_sleep(plan);
    return run();
  }
  // Seconds from now until the timer.
  int64_t timer() const { return (plan.wake_at_us - room.clock_us + kSecond / 2) / kSecond; }
  // -1 when the pin does not wake the node.
  int armed(int gpio) const {
    for (size_t i = 0; i < plan.pin_count; ++i) {
      if (plan.pins[i].gpio == gpio) return plan.pins[i].level ? 1 : 0;
    }
    return -1;
  }
  void power_off() { state = {}; }

  FakePlatform platform;
  FakeHal hal;
  FakeLowPowerHal room;
  WideRegisters hdc1080;
  DeviceConfig device;
  BoardProfile board;
  BatteryConfig config;
  RetainedState state = {};
  SleepPlan plan = {};
};

const std::string kThree = std::string(kHeader) + kBridge + kDoorConf + kPirConf + kSwitchConf;

void test_first_start() {
  Rig rig(kThree + kBatteryConf);
  rig.room.levels[kDoor] = true;
  rig.room.millivolts[kBattery] = 1856;
  CHECK_STR(rig.run(), "office_door_closed office_infra_off office_switch_off office_battery_3712");
  CHECK_EQ(rig.room.radio_starts, 1);
  CHECK_EQ(rig.room.transmissions, 4);
  CHECK(rig.room.peer == std::vector<uint8_t>({2, 0, 0, 0, 0, 1}));
  CHECK(!rig.room.radio_was_on_during_measurement);
  // each pin for the level it does not have now
  CHECK_EQ(rig.armed(kDoor), 0);
  CHECK_EQ(rig.armed(kPir), 1);
  CHECK_EQ(rig.armed(kSwitch), 1);
  CHECK_EQ(rig.timer(), int64_t{1800});
}

void test_changes() {
  Rig rig(kThree);
  rig.run();

  rig.room.change(100, kDoor, true);
  CHECK_STR(rig.next(), "office_door_closed");  // and not the others
  CHECK_EQ(rig.armed(kDoor), 0);
  CHECK_EQ(rig.timer(), int64_t{1700});  // the heartbeat stays where it was
  rig.room.change(100, kDoor, false);
  CHECK_STR(rig.next(), "office_door_open");

  // A press and a release: one message, and no radio for the release
  rig.room.change(10, kSwitch, true);
  rig.room.change(11, kSwitch, false);
  CHECK_STR(rig.next(), "office_switch_on");
  CHECK_EQ(rig.armed(kSwitch), 0);
  CHECK_STR(rig.next(), "");
  CHECK_EQ(rig.room.radio_starts, 0);
  CHECK_EQ(rig.armed(kSwitch), 1);

  // A tap that is over before the pin is read
  rig.room.change(10, kSwitch, true);
  rig.room.change(10.01, kSwitch, false);
  CHECK_STR(rig.next(), "office_switch_off");
  CHECK_EQ(rig.armed(kSwitch), 1);

  // Motion goes on for a while: "on" once, then short wake-ups without radio, then "off"
  rig.room.change(10, kPir, true);
  CHECK_STR(rig.next(), "office_infra_on");
  CHECK_EQ(rig.armed(kPir), -1);  // ignored during the hold time
  CHECK_EQ(rig.timer(), int64_t{60});
  CHECK_STR(rig.next(), "");  // still moving
  CHECK_EQ(rig.room.radio_starts, 0);
  rig.room.change(30, kPir, false);
  CHECK_STR(rig.next(), "");
  CHECK_EQ(rig.armed(kPir), 1);
  CHECK_STR(rig.next(), "office_infra_off");
  CHECK_EQ(rig.armed(kPir), 1);
}

void test_only_acknowledged_counts() {
  Rig rig(std::string(kHeader) + kBridge + kDoorConf);
  rig.run();
  // The bridge gets "closed", but the node does not know that
  rig.room.answers_lost = true;
  rig.room.change(10, kDoor, true);
  rig.next();
  CHECK(!rig.room.received.empty());
  CHECK_EQ(rig.timer(), int64_t{60});
  rig.room.answers_lost = false;
  // Open again before the next attempt. That is the state the bridge acknowledged last, and still has to be sent
  rig.room.change(10, kDoor, false);
  CHECK_STR(rig.next(), "");
  CHECK_STR(rig.next(), "office_door_open");
  CHECK_EQ(rig.state.backoff_s, 0u);
  CHECK_EQ(rig.timer(), int64_t{1730});
}

void test_backoff() {
  Rig rig(kThree + kBatteryConf);
  rig.room.millivolts[kBattery] = 2000;
  rig.run();
  rig.room.bridge_on = false;
  rig.room.change(1, kDoor, true);
  rig.next();
  // Three attempts, then once on each of the other channels. Nothing is tried for the rest
  CHECK_EQ(rig.room.transmissions, 3 + 12);
  for (const int64_t seconds : {60, 120, 240, 480, 960, 1800, 1800, 1800}) {
    CHECK_EQ(rig.timer(), seconds);
    rig.next();
    CHECK_EQ(rig.room.radio_starts, 1);  // every wake-up is one attempt, heartbeats included
    CHECK_EQ(rig.room.transmissions, 15);
  }

  // A change meanwhile is noted without the radio
  rig.room.change(5, kDoor, false);
  rig.next();
  CHECK_EQ(rig.room.radio_starts, 0);
  CHECK_EQ(rig.timer(), int64_t{1795});

  // Back again: everything, since at least one heartbeat was missed
  rig.room.bridge_on = true;
  CHECK_STR(rig.next(), "office_door_open office_infra_off office_switch_off office_battery_4000");
  CHECK_EQ(rig.state.backoff_s, 0u);
  // and the next failure starts from the beginning
  rig.room.bridge_on = false;
  rig.room.change(5, kDoor, true);
  rig.next();
  CHECK_EQ(rig.timer(), int64_t{60});
}

void test_backoff_with_short_heartbeat() {
  Rig rig("room = office\nheartbeat = 20\n" + std::string(kBridge) + kDoorConf);
  rig.room.bridge_on = false;
  rig.run();
  CHECK_EQ(rig.timer(), int64_t{20});
  rig.next();
  CHECK_EQ(rig.timer(), int64_t{20});
}

void test_channel_search() {
  Rig rig(std::string(kHeader) + kBridge + kDoorConf);
  rig.room.bridge_channel = 6;
  CHECK_STR(rig.run(), "office_door_open");
  CHECK_EQ(rig.room.transmissions, 3 + 5);  // 2 to 6
  // remembered during sleep
  rig.room.change(5, kDoor, true);
  CHECK_STR(rig.next(), "office_door_closed");
  CHECK_EQ(rig.room.transmissions, 1);
  // The first channel is one of those that are searched, and one that may not be used is left out
  rig.room.bridge_channel = 1;
  rig.room.change(5, kDoor, false);
  CHECK_STR(rig.next(), "office_door_open");
  CHECK_EQ(rig.room.transmissions, 3 + 1);
  rig.room.bridge_channel = 13;
  rig.room.forbidden_channels = {12, 13};
  rig.room.change(5, kDoor, true);
  CHECK_STR(rig.next(), "");
  CHECK_EQ(rig.room.transmissions, 3 + 10);
  CHECK_EQ(static_cast<int>(rig.state.channel), 1);  // nothing better is known
}

void test_change_while_sending() {
  Rig rig(std::string(kHeader) + kBridge + kDoorConf);
  rig.run();
  rig.room.change(5, kDoor, true);
  // Closes, and opens again while the radio is busy with that
  rig.room.while_sending = [&] { rig.room.levels[kDoor] = false; };
  CHECK_STR(rig.next(), "office_door_closed");
  CHECK_EQ(rig.armed(kDoor), 0);
  rig.room.while_sending = nullptr;
  const int64_t before = rig.room.clock_us;
  CHECK_STR(rig.next(), "office_door_open");
  CHECK_EQ(rig.room.slept_from, before);
  CHECK(rig.room.clock_us - before < kSecond);  // it did not sleep
  CHECK_EQ(rig.armed(kDoor), 1);
}

void test_heartbeat() {
  Rig rig(kThree + kBatteryConf + kClimateConf);
  rig.room.millivolts[kBattery] = 1900;
  const std::string all =
      "office_door_open office_infra_off office_switch_off office_battery_3800 office_temperature_24.5 "
      "office_humidity_50.0";
  CHECK_STR(rig.run(), all);
  CHECK_STR(rig.next(), all);
  CHECK_EQ(rig.timer(), int64_t{1800});

  // Below zero, and a dead battery
  rig.hdc1080.registers[0x00] = {0x3a, 0x00};
  rig.room.millivolts[kBattery] = 0;
  CHECK_STR(rig.next(), "office_door_open office_infra_off office_switch_off office_battery_0 office_temperature_-2.6 "
                        "office_humidity_50.0");

  // What cannot be measured is left out, and does not stop the rest
  rig.room.millivolts.clear();
  rig.hal.i2c.clear();
  CHECK_STR(rig.next(), "office_door_open office_infra_off office_switch_off");
  CHECK_EQ(rig.timer(), int64_t{1800});

  // A heartbeat that is cut off is sent as a whole later, without what has arrived already
  rig.room.millivolts[kBattery] = 1900;
  int count = 0;
  rig.room.while_sending = [&] { rig.room.bridge_on = ++count <= 3; };
  CHECK_STR(rig.next(), "office_door_open office_infra_off office_switch_off");
  CHECK_EQ(rig.timer(), int64_t{60});
  rig.room.while_sending = nullptr;
  rig.room.bridge_on = true;
  CHECK_STR(rig.next(), "office_battery_3800");
  CHECK_EQ(rig.timer(), int64_t{1740});
}

void test_only_values() {
  Rig rig(std::string(kHeader) + kBridge + kClimateConf);
  CHECK_STR(rig.run(), "office_temperature_24.5 office_humidity_50.0");
  CHECK_EQ(rig.plan.pin_count, size_t{0});
  rig.hal.i2c.clear();
  CHECK_STR(rig.next(), "");
  CHECK_EQ(rig.room.radio_starts, 0);
  CHECK_EQ(rig.timer(), int64_t{1800});
}

void test_faults() {
  Rig rig(std::string(kHeader) + kBridge + kDoorConf);
  rig.room.radio_broken = true;
  CHECK_STR(rig.run(), "");
  CHECK_EQ(rig.room.transmissions, 0);
  CHECK_EQ(rig.timer(), int64_t{60});
  rig.room.radio_broken = false;
  CHECK_STR(rig.next(), "office_door_open");

  // An empty battery gives in when the radio starts. The next start has to leave that alone for a while
  rig.power_off();
  rig.room.reason = {0, true};
  CHECK_STR(rig.run(), "");
  CHECK_EQ(rig.room.radio_starts, 0);
  CHECK_EQ(rig.timer(), int64_t{60});
  CHECK_EQ(rig.armed(kDoor), 1);
  CHECK_STR(rig.next(), "office_door_open");
}

// Everything a pin can be read as, against what the bridge has at the end.
void test_nothing_is_lost() {
  Rig rig(std::string(kHeader) + kBridge + kDoorConf);
  unsigned random = 12345;
  const auto roll = [&](unsigned sides) {
    random = random * 1103515245u + 12345u;
    return random / 65536u % sides;
  };
  std::string last;
  rig.room.while_sending = [&] {
    if (roll(4) == 0) rig.room.levels[kDoor] = !rig.room.levels[kDoor];
    rig.room.answers_lost = roll(3) == 0;
  };
  const auto note = [&](const std::string&) {
    if (!rig.room.received.empty()) last = rig.room.received.back();
  };
  note(rig.run());
  for (int i = 0; i < 2000; ++i) {
    rig.room.bridge_on = roll(5) != 0;
    if (roll(2) == 0) rig.room.change(1 + roll(300), kDoor, roll(2) == 0);
    note(rig.next());
  }
  rig.room.while_sending = nullptr;
  rig.room.answers_lost = false;
  rig.room.bridge_on = true;
  rig.room.changes.clear();
  for (int i = 0; i < 20 && rig.state.backoff_s != 0; ++i) note(rig.next());
  CHECK_EQ(rig.state.backoff_s, 0u);
  note(rig.next());
  CHECK_STR(last, rig.room.levels[kDoor] ? "office_door_closed" : "office_door_open");
}

void test_antenna() {
  const std::string board = std::string(kBoard) + "antenna.enable = 3\nantenna.select = 14\n";
  Rig rig(std::string(kHeader) + kBridge + kDoorConf, board);
  rig.hal.levels = {{3, true}, {14, true}};
  rig.run();
  CHECK(rig.hal.modes[3] == LANOT_GPIO_OUTPUT && rig.hal.modes[14] == LANOT_GPIO_OUTPUT);
  CHECK(!rig.hal.levels[3] && !rig.hal.levels[14]);
  // Only together with the radio
  rig.hal.modes.clear();
  rig.room.change(1, kDoor, true);
  rig.room.bridge_on = false;
  rig.next();
  rig.hal.modes.clear();
  rig.room.change(1, kDoor, false);
  rig.next();
  CHECK(rig.hal.modes.empty());

  Rig without(std::string(kHeader) + kBridge + kDoorConf);
  without.run();
  CHECK(without.hal.modes.empty());
}

// The message of the error, or "" when the configuration is good.
std::string problem(const std::string& text, const std::string& board_text = kBoard) {
  DeviceConfig device;
  BoardProfile board;
  CHECK_EQ(device.parse(text.data(), text.size(), nullptr), LANOT_OK);
  CHECK_EQ(board.parse(board_text.data(), board_text.size(), nullptr), LANOT_OK);
  BatteryConfig config;
  BatteryConfigError error;
  const lanot_err_t result = load_battery_config(device, board, kEsp32C6Pins, &config, &error);
  CHECK_EQ(result == LANOT_OK, error.message[0] == '\0');
  return error.message;
}

void test_config() {
  const std::string head = kHeader;
  const std::string good = head + kBridge + kDoorConf;
  CHECK_STR(problem(good), "");

  CHECK_STR(problem(std::string(kBridge) + kDoorConf), "room is not set");
  CHECK_STR(problem("room = living_room\n" + std::string(kBridge) + kDoorConf),
            "room \"living_room\" has an underscore, which the bridge splits messages on");
  CHECK_STR(problem("room = living-room2\n" + std::string(kBridge) + kDoorConf), "");
  CHECK_STR(problem("room = a/b\n" + std::string(kBridge) + kDoorConf), "room \"a/b\" can only have letters, digits and -");
  CHECK_STR(problem("room =\n" + std::string(kBridge) + kDoorConf), "room has to have 1 to 23 characters");
  CHECK_STR(problem("heartbeat = 5\n" + good.substr(0, head.find("heartbeat")) + kBridge + kDoorConf),
            "device: heartbeat has to be a number from 10 to 86400");
  CHECK_STR(problem("awake = long\n" + good), "device: awake has to be a number from 0 to 60000");
  CHECK_STR(problem("pull_down = maybe\n" + good), "pull_down is not true or false");

  CHECK_STR(problem(head + kDoorConf), "there is no [Bridge]");
  CHECK_STR(problem(head + kBridge), "there is nothing to report: no sensor, no battery");
  const auto address = [&](const std::string& text) {
    return problem(head + "[Bridge bridge]\naddress = " + text + "\n" + kDoorConf);
  };
  CHECK_STR(address("00:00:00:00:00:00"),
            "Bridge: address is still the placeholder, put the MAC address of the bridge there");
  CHECK_STR(address("ff:ff:ff:ff:ff:ff"), "Bridge: address is for a group, not for one device");
  CHECK_STR(address("0A:bC:00:00:00:01"), "");
  for (const char* bad : {"", "02:00:00:00:00", "02:00:00:00:00:001", "02-00-00-00-00-01", "02:00:00:00:00:0g"}) {
    CHECK_STR(address(bad), "Bridge: address has to look like 00:11:22:33:44:55");
  }
  CHECK_STR(problem(head + "[Bridge b]\naddress = 02:00:00:00:00:01\nchannel = 14\n" + kDoorConf),
            "Bridge: channel has to be a number from 1 to 13");

  // Pins
  CHECK_STR(problem(good + "[Contact window]\npin = led0\n"),
            "window: GPIO 15 cannot wake this chip from deep sleep");
  CHECK_STR(problem(good + "[Contact window]\npin = gpio7\n"), "");
  CHECK_STR(problem(good + "[Contact window]\npin = gpio8\n"), "window: GPIO 8 cannot wake this chip from deep sleep");
  CHECK_STR(problem(good + "[Contact window]\npin = gpio100\n"),
            "window: GPIO 100 cannot wake this chip from deep sleep");
  CHECK_STR(problem(good + "[Contact window]\npin = gpio0\n"), "window: GPIO 0 is used twice");
  CHECK_STR(problem(good + "[Contact window]\npin = aux0\n"), "window: board test has no pin aux0");
  CHECK_STR(problem(good + "[Contact window]\n"), "window: pin is not set");
  CHECK_STR(problem(good + "[Contact back_door]\npin = gpio1\n"),
            "section name \"back_door\" has an underscore, which the bridge splits messages on");
  CHECK_STR(problem(good + "[Battery battery]\npin = gpio7\n"), "battery: GPIO 7 cannot measure a voltage");
  CHECK_STR(problem(good + "[Battery battery]\npin = gpio6\ndivider = 1\n"),
            "battery: divider has to be a number from 1000 to 100000");
  // The antenna switch of a XIAO is on the pin that measures the battery on the other board
  const std::string xiao = std::string(kBoard) + "antenna.enable = 3\nantenna.select = 14\n";
  CHECK_STR(problem(good + "[Battery battery]\npin = gpio3\n", xiao), "battery: GPIO 3 is used twice");
  CHECK_STR(problem(good, std::string(kBoard) + "antenna.enable = 3\n"),
            "board test has only one of antenna.enable and antenna.select");
  // I2C on pins that can wake the chip
  const std::string low = "board = low\ndoor0 = 0\naux0 = 6\ni2c0.sda = 6\ni2c0.scl = 7\n";
  CHECK_STR(problem(good + "[Contact aux]\npin = aux0\n" + kClimateConf, low), "i2c0.sda: GPIO 6 is used twice");
  CHECK_STR(problem(good + kClimateConf, "board = none\ndoor0 = 0\n"), "hdc1080: board none has no I2C pins");

  CHECK_STR(problem(good + "[Motion infra]\npin = pir0\nhold = 3601\n"), "infra: hold has to be a number from 0 to 3600");
  CHECK_STR(problem(good + "[Switch switch]\npin = switch0\nmode = both\n"), "switch: mode is not button or level");
  CHECK_STR(problem(good + "[Led led]\npin = led0\n"), "a sleeping node has no module Led");
  CHECK_STR(problem(good + "[Led led]\nenabled = false\n"), "");
}

void test_modes() {
  Rig rig(std::string("pull_down = true\n") + kHeader + kBridge + "[Motion infra]\npin = pir0\nhold = 0\n" +
          "[Switch switch]\npin = switch0\nmode = level\n");
  rig.run();
  CHECK(rig.room.pull_downs[kPir] && rig.room.pull_downs[kSwitch]);
  rig.room.change(1, kPir, true);
  CHECK_STR(rig.next(), "office_infra_on");
  CHECK_EQ(rig.armed(kPir), 0);
  rig.room.change(1, kPir, false);
  CHECK_STR(rig.next(), "office_infra_off");
  rig.room.change(1, kSwitch, true);
  CHECK_STR(rig.next(), "office_switch_on");
  rig.room.change(1, kSwitch, false);
  CHECK_STR(rig.next(), "office_switch_off");
}

// The examples in the repository, which have everything but the address of a bridge.
void test_examples(const std::string& firmware) {
  for (const std::string name : {"xiao-esp32c6", "room-sensor-01a"}) {
    const std::string board = read(firmware + "/boards/" + name + ".conf");
    std::string text = read(firmware + "/devices/room-sensor/room-sensor." + name + ".conf");
    CHECK_STR(problem(text, board), "Bridge: address is still the placeholder, put the MAC address of the bridge there");
    const std::string placeholder = "address = 00:00:00:00:00:00";
    const size_t at = text.find(placeholder);
    CHECK(at != std::string::npos);
    if (at == std::string::npos) continue;
    text.replace(at, placeholder.size(), "address = 02:00:00:00:00:01");

    Rig rig(text, board);
    CHECK_STR(rig.device.get("device"), "room-sensor");
    CHECK_STR(rig.board.name(), name);
    CHECK_EQ(rig.config.awake_ms, 0u);
    const bool xiao = name == "xiao-esp32c6";
    CHECK_EQ(rig.config.pull_down, xiao);
    CHECK_EQ(rig.config.antenna_enable, xiao ? 3 : kNoPin);
    CHECK_EQ(rig.config.battery_gpio, xiao ? kNoPin : 3);
    rig.room.millivolts[3] = 1900;
    CHECK_STR(rig.run(), std::string("office_door_open office_infra_off office_switch_off") +
                             (xiao ? "" : " office_battery_3800"));

    // All of it has to go together
    std::string all = text;
    const std::string off = "enabled = false\n";
    for (size_t i = all.find(off); i != std::string::npos; i = all.find(off)) all.erase(i, off.size());
    CHECK_STR(problem(all, board), "");
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  test_first_start();
  test_changes();
  test_only_acknowledged_counts();
  test_backoff();
  test_backoff_with_short_heartbeat();
  test_channel_search();
  test_change_while_sending();
  test_heartbeat();
  test_only_values();
  test_faults();
  test_nothing_is_lost();
  test_antenna();
  test_config();
  test_modes();
  test_examples(argv[1]);
  return check::report();
}
