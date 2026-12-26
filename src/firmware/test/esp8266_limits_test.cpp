// The limits in ../esp8266/CMakeLists.txt against the configuration that the ESP8266 image has. The other tests have the
// limits of the larger chips. Argument: the folder src/firmware.
#include <cstdio>
#include <fstream>
#include <iterator>

#include "check.hpp"
#include "fake_devices.hpp"
#include "fake_services.hpp"
#include "lanot/lanot_drivers.h"
#include "prometheus/command_table.hpp"
#include "prometheus/local_events.hpp"
#include "prometheus/server_limits.hpp"

namespace {

using namespace prometheus;

std::string read(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(file), {});
}

std::string without_comments(const std::string& text) {
  std::string result;
  bool comment = false;
  bool start = true;
  for (const char c : text) {
    if (start) comment = c == '#' || c == ';';
    if (!comment || c == '\n') result += c;
    start = c == '\n';
  }
  return result;
}

void replace_all(std::string& text, const std::string& from, const std::string& to) {
  for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
    text.replace(at, from.size(), to);
  }
}

// The lines that are logged.
std::vector<std::string> start(const std::string& conf, const BoardProfile& board, bool report) {
  static FakePlatform platform;
  platform.logged.clear();
  FakeHal hal;
  Breadboard breadboard(hal);
  core_init(&platform, &hal);
  static DeviceConfig config;
  ConfigError error = {};
  CHECK_EQ(config.parse(conf.data(), conf.size(), &error), LANOT_OK);
  Node root("Test");
  ModuleManager modules(root);
  modules.load(config, board);

  static CommandTable table;
  CHECK_EQ(table.rebuild(root), LANOT_OK);
  size_t nodes = 0;
  for (const Node* node = root.next(&root); node != nullptr; node = node->next(&root)) ++nodes;
  Dispatcher dispatcher(root, platform);
  FrameParser parser;
  const std::string cap = send_datagram(dispatcher, parser, "cap\r\n");
  CHECK(cap.size() > 2 * table.size());
  // Room for a feature or two. The table takes 16 bytes of static memory for each
  CHECK(table.size() + 8 <= kMaxCommands);
  CHECK(cap.size() + kMaxResponseHead + kMaxCallback + 16 <= kMaxReply);
  if (report) {
    printf("%zu bytes of configuration of %zu, %zu modules of %zu, %zu nodes of %zu, %zu commands of %zu, cap has %zu of "
           "%zu bytes\n",
           conf.size(), kMaxConfigText, module_count(), kMaxModules, nodes, kMaxNodes, table.size(), kMaxCommands,
           cap.size(), kMaxReply);
  }
  return platform.logged;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  const std::string firmware = argv[1];
  lanot_register_builtin_modules();
  CHECK_EQ(lanot_net_register(), LANOT_OK);
  CHECK_EQ(lanot_ota_register(), LANOT_OK);
  CHECK_EQ(lanot_drivers_register(), LANOT_OK);
  CHECK_EQ(register_local_events(), LANOT_OK);

  // As the build puts it in the image
  const std::string conf = without_comments(read(firmware + "/devices/nodetest/nodetest.esp8266.conf"));
  CHECK(!conf.empty());
  for (const char* name : {"nodemcu-esp12e", "lolin-d1-mini", "lanot-pcb-rev-c"}) {
    const std::string text = read(firmware + "/boards/" + name + ".conf");
    BoardProfile board;
    CHECK_EQ(board.parse(text.data(), text.size(), nullptr), LANOT_OK);
    CHECK_EQ(start(conf, board, false).size(), size_t{0});

    // Every device has to fit, but not on the same pins
    std::string all = conf;
    replace_all(all, "enabled = false\n", "");
    const std::vector<std::string> logged = start(all, board, false);
    CHECK(!logged.empty());
    CHECK(logged.empty() || logged.front().find("is used twice, as ") != std::string::npos);
    for (const std::string& line : logged) printf("%s: %s\n", name, line.c_str());
  }

  // A board with pins for all of it, and the longest address for updates that the image takes (LANOT_OTA_MAX_URL). The
  // commands are the same with and without a public key
  const BoardPin pins[] = {{"led0", 2}, {"adc0", 17}, {"i2c0.sda", 4}, {"i2c0.scl", 5}, {"dht0", 12}, {"ow0", 13},
                           {"np0", 14}, {"spi0.sck", 20}, {"spi0.mosi", 21}, {"spi0.cs", 22}};
  BoardProfile board;
  CHECK_EQ(board.load("large", pins, sizeof pins / sizeof pins[0]), LANOT_OK);
  std::string all = conf;
  const std::string ota = "[Ota ota]\nprefix = o\n";
  CHECK(all.find(ota) != std::string::npos);
  std::string url = "https://example.com/";  // what the fake takes. The image wants http://
  url.resize(191, 'x');
  replace_all(all, ota, ota + "url = " + url + "\n");
  replace_all(all, "enabled = false\n", "");
  for (const std::string& line : start(all, board, true)) check::that(false, __FILE__, __LINE__, line);
  return check::report();
}
