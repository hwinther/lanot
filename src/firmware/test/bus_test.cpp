// Tests of the bus functions in the C interface, and of `rescan`.
#include "check.hpp"
#include "fake_devices.hpp"

using namespace prometheus;

namespace {

FakePlatform platform;
FakeHal hal;

lanot_err_t open(const std::string& options, lanot_i2c_t* device) {
  const std::string text = "[Any name]\n" + options;
  DeviceConfig config;
  CHECK_EQ(config.parse(text.data(), text.size(), nullptr), LANOT_OK);
  const BoardPin pins[] = {{"i2c0.sda", 21}, {"i2c0.scl", 22}, {"i2c1.sda", 32}};
  BoardProfile board;
  CHECK_EQ(board.load("test", pins, 3), LANOT_OK);
  const ModuleConfig module_config(config, 0, board);
  return lanot_i2c_open(&module_config, 0x3c, 400000, device);
}

void test_i2c() {
  lanot_i2c_t device = {};
  CHECK_EQ(open("", &device), LANOT_OK);
  CHECK_EQ(static_cast<int>(device.bus), 0);
  CHECK_EQ(static_cast<int>(device.address), 0x3c);
  CHECK_EQ(device.hz, 400000u);
  CHECK_EQ(hal.i2c_pins[0].first, 21);
  CHECK_EQ(hal.i2c_pins[0].second, 22);

  CHECK_EQ(open("bus = i2c1", &device), LANOT_ERR_NOT_FOUND);  // no i2c1.scl on this board
  for (const char* bad : {"bus = i2c2", "bus = spi0", "bus = i2c", "bus = i2c00", "addr = 0x78", "addr = 7", "addr = x",
                          "addr = 0x3cz", "addr =", "hz = 0", "hz = fast"}) {
    CHECK_EQ(open(bad, &device), LANOT_ERR_INVALID_ARG);
  }
  CHECK_EQ(open("addr = 61\nhz = 100000\nbus = i2c0", &device), LANOT_OK);
  CHECK_EQ(static_cast<int>(device.address), 61);
  CHECK_EQ(device.hz, 100000u);

  CHECK_EQ(lanot_i2c_probe(&device), LANOT_ERR_NO_RESPONSE);
  ByteRegisters registers;
  registers.set(0x10, {1, 2, 3});
  hal.i2c[{0, 61}] = &registers;
  CHECK_EQ(lanot_i2c_probe(&device), LANOT_OK);
  const uint8_t out[] = {0x11, 7};
  uint8_t in[3] = {};
  CHECK_EQ(lanot_i2c_write(&device, out, 2), LANOT_OK);
  const uint8_t reg = 0x10;
  CHECK_EQ(lanot_i2c_write_read(&device, &reg, 1, in, 3), LANOT_OK);
  CHECK_EQ(in[0] * 100 + in[1] * 10 + in[2], 173);
  registers.pointer = 0x11;
  CHECK_EQ(lanot_i2c_read(&device, in, 1), LANOT_OK);
  CHECK_EQ(static_cast<int>(in[0]), 7);
  CHECK_EQ(hal.last_timeout_ms, 20u + 0u);  // 27 bits at 100 kHz are nothing
  const std::vector<uint8_t> frame(1025);
  CHECK_EQ(lanot_i2c_write(&device, frame.data(), frame.size()), LANOT_OK);
  CHECK_EQ(hal.last_timeout_ms, 20u + 184u);  // twice the 92 ms that it takes

  CHECK_EQ(lanot_i2c_write(&device, out, 0), LANOT_ERR_INVALID_ARG);
  CHECK_EQ(lanot_i2c_read(&device, in, 0), LANOT_ERR_INVALID_ARG);
  CHECK_EQ(lanot_i2c_write_read(&device, out, 1, in, 0), LANOT_ERR_INVALID_ARG);
  hal.stuck = true;
  CHECK_EQ(lanot_i2c_probe(&device), LANOT_ERR_TIMEOUT);
  CHECK_EQ(lanot_i2c_read(&device, in, 1), LANOT_ERR_TIMEOUT);
  hal.stuck = false;
  hal.i2c.clear();
  CHECK_EQ(lanot_i2c_write(&device, out, 2), LANOT_ERR_NO_RESPONSE);
}

std::string hex(const uint8_t* data, size_t length) {
  std::string text;
  for (size_t i = 0; i < length; ++i) {
    char byte[3];
    snprintf(byte, sizeof byte, "%02x", data[i]);
    text += byte;
  }
  return text;
}

void test_onewire() {
  // the example in Maxim application note 27
  const uint8_t example[] = {0x02, 0x1c, 0xb8, 0x01, 0, 0, 0, 0xa2};
  CHECK_EQ(static_cast<int>(lanot_onewire_crc8(example, 7)), 0xa2);
  CHECK_EQ(static_cast<int>(lanot_onewire_crc8(example, 8)), 0);

  uint8_t roms[8][8];
  size_t count = 99;
  CHECK_EQ(lanot_onewire_reset(4), LANOT_ERR_NO_RESPONSE);
  CHECK_EQ(lanot_onewire_scan(4, roms, 8, &count), LANOT_ERR_NO_RESPONSE);
  CHECK_EQ(count, 0u);

  FakeThermometers line;
  hal.onewire[4] = &line;
  const Bytes scratchpad(8);
  // conflicts in the first bit, in the last, and one that only shows on one branch
  const std::vector<Bytes> added = {{0x28, 1, 2, 3, 4, 5, 6}, {0x28, 1, 2, 3, 4, 5, 0x86}, {0x10, 9, 0, 0, 0, 0, 0},
                                    {0x28, 0, 2, 3, 4, 5, 6}, {0x29, 1, 2, 3, 4, 5, 6}};
  for (const Bytes& rom : added) line.add(rom, scratchpad);
  CHECK_EQ(lanot_onewire_reset(4), LANOT_OK);
  CHECK_EQ(lanot_onewire_scan(4, roms, 8, &count), LANOT_OK);
  CHECK_EQ(count, added.size());
  for (const FakeThermometers::Device& device : line.devices) {
    int found = 0;
    for (size_t i = 0; i < count; ++i) found += hex(roms[i], 8) == hex(device.rom.data(), 8) ? 1 : 0;
    CHECK_EQ(found, 1);
  }
  CHECK_EQ(lanot_onewire_scan(4, roms, 2, &count), LANOT_OK);
  CHECK_EQ(count, 2u);

  line.devices[0].rom[7] ^= 1;  // a disturbed bit
  CHECK_EQ(lanot_onewire_scan(4, roms, 8, &count), LANOT_FAIL);
  hal.stuck = true;
  CHECK_EQ(lanot_onewire_reset(4), LANOT_ERR_TIMEOUT);
  CHECK_EQ(lanot_onewire_scan(4, roms, 8, &count), LANOT_ERR_TIMEOUT);
  hal.stuck = false;
  hal.onewire.clear();
}

// --- rescan, with a module whose device comes and goes ---

lanot_err_t probe_result = LANOT_ERR_NO_RESPONSE;
std::vector<lanot_err_t> check_results;  // one per call, then LANOT_OK
int removed = 0;

lanot_err_t plug_name(lanot_node_t* node, const lanot_args_t*, lanot_reply_t* reply) {
  lanot_reply_str(reply, lanot_node_name(node));
  return LANOT_OK;
}
const lanot_command_t kPlugCommands[] = {
    {"name", "n", true, LANOT_OPEN, plug_name, LANOT_READ, LANOT_TYPE_STRING, nullptr, nullptr}, LANOT_COMMAND_END};

lanot_err_t plug_check(lanot_node_t*) {
  if (check_results.empty()) return LANOT_OK;
  const lanot_err_t result = check_results.front();
  check_results.erase(check_results.begin());
  return result;
}
void plug_remove(lanot_node_t*) { ++removed; }
lanot_err_t plug_probe(const lanot_config_t* cfg, lanot_node_t* parent);
const lanot_module_t kPlug = {"Plug", 1, LANOT_ABI_VERSION, plug_probe, plug_remove, kPlugCommands, plug_check};
lanot_err_t plug_probe(const lanot_config_t* cfg, lanot_node_t* parent) {
  // the node comes first, so a failing probe also shows that it is cleaned up
  const lanot_err_t error =
      lanot_node_create(parent, &kPlug, lanot_config_name(cfg), lanot_config_prefix(cfg), nullptr, nullptr);
  return error == LANOT_OK ? probe_result : error;
}

void test_rescan() {
  CHECK_EQ(lanot_register_builtin_modules(), LANOT_OK);
  CHECK_EQ(lanot_module_register(&kPlug), LANOT_OK);
  const char text[] = "[Plug p]\nprefix = p\n[Led led]\nprefix = l\npin = gpio2\n[Plug off]\nenabled = false\n";
  DeviceConfig config;
  CHECK_EQ(config.parse(text, strlen(text), nullptr), LANOT_OK);
  BoardProfile board;
  Node root("Root");
  Dispatcher dispatcher(root, platform);
  FrameParser parser;
  const auto udp = [&](const char* request) { return send_datagram(dispatcher, parser, request); };
  CHECK_STR(udp("rescan\r\n"), "");
  platform.logged.clear();
  {
    ModuleManager modules(root);
    // not connected is not an error
    CHECK_EQ(modules.load(config, board), LANOT_OK);
    CHECK_EQ(modules.status(0), LANOT_ERR_NO_RESPONSE);
    CHECK_EQ(modules.status(2), LANOT_ERR_NOT_SUPPORTED);
    CHECK_EQ(platform.logged.size(), 1u);
    CHECK_STR(platform.logged.at(0), "not connected: Plug p");
    CHECK_EQ(removed, 1);
    CHECK_STR(udp("cap\r\n"), "l0 l1 lv\r\n");
    CHECK_STR(udp("rescan\r\ncap\r\n"), "l0 l1 lv\r\n");

    probe_result = LANOT_OK;
    platform.logged.clear();
    CHECK_STR(udp("rescan\r\ncap\r\npn\r\n"), "l0 l1 lv pn\r\np\r\n");
    CHECK_STR(platform.logged.at(0), "added: Plug p");
    CHECK_EQ(modules.status(0), LANOT_OK);
    // still there, and one error is forgiven
    check_results = {LANOT_ERR_NO_RESPONSE};
    CHECK_STR(udp("rescan\r\ncap\r\n"), "l0 l1 lv pn\r\n");
    CHECK_EQ(removed, 2);

    platform.logged.clear();
    check_results = {LANOT_ERR_NO_RESPONSE, LANOT_ERR_TIMEOUT};
    CHECK_STR(udp("rescan\r\ncap\r\n"), "l0 l1 lv\r\n");
    CHECK_STR(platform.logged.at(0), "removed: Plug p");
    CHECK_EQ(platform.logged.size(), 1u);
    CHECK_EQ(removed, 3);
    CHECK_EQ(modules.status(0), LANOT_ERR_NO_RESPONSE);
    CHECK_STR(udp("rescan\r\ncap\r\n"), "l0 l1 lv pn\r\n");
  }
  // the command goes away with the modules
  CHECK_STR(udp("rescan\r\n"), "");
  CHECK_EQ(removed, 4);
}

// One pin with two names, on a board that has too few
void test_pin_uses() {
  const BoardPin pins[] = {{"led0", 2}, {"np0", 2}, {"i2c0.sda", 4}, {"dht0", 12}};
  BoardProfile board;
  CHECK_EQ(board.load("small", pins, 4), LANOT_OK);
  Node root("Root");
  ModuleManager modules(root);
  const auto load = [&](const std::string& text) {
    static DeviceConfig config;
    CHECK_EQ(config.parse(text.data(), text.size(), nullptr), LANOT_OK);
    platform.logged.clear();
    return modules.load(config, board);
  };
  CHECK_EQ(load("[Led a]\nprefix = a\npin = led0\n[Led b]\nprefix = b\npin = np0\n[Led c]\nprefix = c\npin = dht0\n"),
           LANOT_ERR_INVALID_STATE);
  CHECK_EQ(modules.status(0), LANOT_OK);
  CHECK_EQ(modules.status(1), LANOT_ERR_INVALID_STATE);
  CHECK_EQ(modules.status(2), LANOT_OK);
  CHECK_STR(platform.logged.at(0), "GPIO 2 is used twice, as led0 and as np0");
  modules.rescan();  // the same again
  CHECK_EQ(modules.status(1), LANOT_ERR_INVALID_STATE);
  CHECK_EQ(modules.status(0), LANOT_OK);
  modules.unload();

  // Free again after unload(), and a number is a name too
  CHECK_EQ(load("[Led b]\nprefix = b\npin = np0\n[Led a]\nprefix = a\npin = gpio2\n"), LANOT_ERR_INVALID_STATE);
  CHECK_STR(platform.logged.at(0), "GPIO 2 is used twice, as np0 and as gpio2");
  modules.unload();
  CHECK_EQ(load("[Led a]\nprefix = a\npin = gpio2\n[Led b]\nprefix = b\npin = np0\n"), LANOT_ERR_INVALID_STATE);
  CHECK_STR(platform.logged.at(0), "GPIO 2 is used twice, as a GPIO number and as np0");
  modules.unload();
  CHECK_EQ(load("[Led a]\nprefix = a\npin = dht0\n[Led b]\nprefix = b\npin = dht0\n"), LANOT_OK);  // shared
  modules.unload();
  CHECK_EQ(load("[Led a]\nenabled = false\nprefix = a\npin = led0\n[Led b]\nprefix = b\npin = np0\n"), LANOT_OK);
}

}  // namespace

int main() {
  core_init(&platform, &hal);
  test_i2c();
  test_onewire();
  test_rescan();
  test_pin_uses();
  return check::report();
}
