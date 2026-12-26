// Reads every board profile and device configuration in the repository, so that a mistake in one shows here and not
// when a device boots. Argument: the folder src/firmware.
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

#include "check.hpp"
#include "fake_bridge.hpp"
#include "fake_devices.hpp"
#include "fake_services.hpp"
#include "lanot/lanot_drivers.h"
#include "prometheus/local_events.hpp"

namespace {

using namespace prometheus;
namespace fs = std::filesystem;

struct ConfFile {
  fs::path path;
  std::string text;
};

ConfFile read(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  return {path, std::string(std::istreambuf_iterator<char>(file), {})};
}

std::vector<ConfFile> conf_files(const fs::path& folder) {
  std::vector<ConfFile> files;
  for (const fs::directory_entry& entry : fs::directory_iterator(folder)) {
    if (entry.path().extension() == ".conf") files.push_back(read(entry.path()));
  }
  std::sort(files.begin(), files.end(), [](const ConfFile& a, const ConfFile& b) { return a.path < b.path; });
  return files;
}

template <typename T>
bool parse(const ConfFile& file, T& target) {
  ConfigError error = {};
  if (target.parse(file.text.data(), file.text.size(), &error) == LANOT_OK) return true;
  check::that(false, file.path.c_str(), static_cast<int>(error.line), error.message);
  return false;
}

// Battery nodes have a configuration of their own kind, and boards with other pins. battery_test reads those.
bool for_battery(const std::string& name) {
  return name == "room-sensor" || name == "room-sensor-01a" || name == "xiao-esp32c6";
}

// Every device has to start on every board, with nothing connected and with everything.
void test_device(const ConfFile& file, const std::vector<ConfFile>& boards, bool connected) {
  static DeviceConfig config;
  if (!parse(file, config)) return;
  const char* name = config.get("device");
  CHECK_STR(name != nullptr ? name : "", file.path.parent_path().filename().string());
  CHECK(config.module_count() > 0);
  bool reset_enabled = false;
  if (config.get("reset_enabled") != nullptr) CHECK(parse_bool(config.get("reset_enabled"), &reset_enabled));

  for (const ConfFile& board_file : boards) {
    static BoardProfile board;
    if (!parse(board_file, board)) continue;
    static FakePlatform platform;
    FakeHal hal;
    std::unique_ptr<Breadboard> breadboard;
    if (connected) breadboard = std::make_unique<Breadboard>(hal);
    platform.logged.clear();
    core_init(&platform, &hal);
    Node root("Test");
    ModuleManager modules(root);
    modules.load(config, board);
    for (const std::string& message : platform.logged) {
      if (!connected && message.compare(0, 14, "not connected:") == 0) continue;
      check::that(false, file.path.c_str(), 0, message + ", on " + board.name());
    }
    // Of two commands with the same key only one is left, for example because two modules have the same prefix
    size_t commands = 0;
    for (const Node* node = root.next(&root); node != nullptr; node = node->next(&root)) {
      for (const lanot_command_t* command = node->commands(); command != nullptr && command->name != nullptr; ++command) {
        ++commands;
      }
    }
    static CommandTable table;
    CHECK_EQ(table.rebuild(root), LANOT_OK);
    CHECK_EQ(table.size(), commands);
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  const fs::path firmware = argv[1];
  lanot_register_builtin_modules();
  CHECK_EQ(lanot_net_register(), LANOT_OK);
  CHECK_EQ(lanot_ota_register(), LANOT_OK);
  CHECK_EQ(lanot_drivers_register(), LANOT_OK);
  CHECK_EQ(register_local_events(), LANOT_OK);
  FakeBridgeHal bridge_hal;
  FakeBridgeStore bridge_store;
  CHECK_EQ(register_bridge(bridge_hal, bridge_store), LANOT_OK);

  std::vector<ConfFile> boards = conf_files(firmware / "boards");
  CHECK(!boards.empty());
  for (const ConfFile& file : boards) {
    BoardProfile board;
    // The build picks a profile by its file name, which is also what updates are checked against. uname shows the name inside
    if (parse(file, board)) CHECK_STR(board.name(), file.path.stem().string());
  }

  boards.erase(std::remove_if(boards.begin(), boards.end(),
                              [](const ConfFile& file) { return for_battery(file.path.stem().string()); }),
               boards.end());

  size_t devices = 0;
  for (const fs::directory_entry& entry : fs::directory_iterator(firmware / "devices")) {
    if (!entry.is_directory() || for_battery(entry.path().filename().string())) continue;
    for (const ConfFile& file : conf_files(entry.path())) {
      test_device(file, boards, false);
      test_device(file, boards, true);
      ++devices;
    }
  }
  CHECK(devices > 0);
  printf("%zu boards, %zu devices\n", boards.size(), devices);
  return check::report();
}
