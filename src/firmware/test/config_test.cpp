// Reads every board profile and device configuration in the repository, so that a mistake in one shows here and not
// when a device boots. Argument: the folder src/firmware.
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

#include "check.hpp"
#include "fake_devices.hpp"
#include "lanot/lanot_drivers.h"
#include "lanot/lanot_net.h"
#include "prometheus_ota/update_rules.hpp"

// The module "Network" is real, what is behind it is not.
lanot_err_t lanot_net_get_status(lanot_net_status_t* status) {
  *status = {};
  return LANOT_OK;
}
lanot_err_t lanot_net_set_credentials(const char*, const char*) { return LANOT_OK; }
lanot_err_t lanot_net_forget(void) { return LANOT_OK; }
lanot_err_t lanot_net_open_setup(void) { return LANOT_OK; }
// Nor behind the module "Ota", except the check of the URL.
lanot_err_t lanot_ota_set_source(const char* url) {
  char out[prometheus::ota::kMaxSourceUrl];
  return prometheus::ota::make_source_url(url, "esp32s31", out) ? LANOT_OK : LANOT_ERR_INVALID_ARG;
}
lanot_ota_start_t lanot_ota_start(void) { return LANOT_OTA_NO_SOURCE; }
void lanot_ota_get_status(lanot_ota_status_t* status) { *status = {}; }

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

// Every device has to start on every board, with nothing connected and with everything. When a device comes that needs a
// certain board, this needs a list.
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

  const std::vector<ConfFile> boards = conf_files(firmware / "boards");
  CHECK(!boards.empty());
  for (const ConfFile& file : boards) {
    BoardProfile board;
    // The build picks a profile by its file name, and uname shows the name inside
    if (parse(file, board)) CHECK_STR(board.name(), file.path.stem().string());
  }

  size_t devices = 0;
  for (const fs::directory_entry& entry : fs::directory_iterator(firmware / "devices")) {
    if (!entry.is_directory()) continue;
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
