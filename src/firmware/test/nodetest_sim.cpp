// nodetest as a Linux program: the real configuration, modules, servers and LocalEvents, on fake devices that take as long
// as real ones. For client_test.py and html5ui_test.py.
//
//   nodetest_sim <address> <board profile> <device configuration>
//
// Listens on ports 9195 and 8080 of the address, and prints what the display shows each time it changes.
#include <arpa/inet.h>
#include <signal.h>
#include <time.h>

#include <atomic>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>

#include "display_text.hpp"
#include "fake_devices.hpp"
#include "fake_services.hpp"
#include "lanot/lanot_drivers.h"
#include "prometheus/local_events.hpp"
#include "prometheus/network_server.hpp"
#include "timed_hal.hpp"

using namespace prometheus;

namespace {

void sleep_us(uint64_t microseconds) {
  const timespec pause = {static_cast<time_t>(microseconds / 1000000), static_cast<long>(microseconds % 1000000) * 1000};
  nanosleep(&pause, nullptr);
}

class RealTimeHal final : public TimedHal {
 public:
  uint32_t millis() override {
    timespec now = {};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<uint32_t>(now.tv_sec * 1000 + now.tv_nsec / 1000000);
  }

 protected:
  // In portions, since a sleep takes longer than the time slot of one bit
  void spend(uint64_t microseconds) override {
    owed_ += microseconds;
    if (owed_ < 1000) return;
    sleep_us(owed_);
    owed_ = 0;
  }

 private:
  uint64_t owed_ = 0;
};

std::atomic<bool> g_set_key{false};

class SimPlatform final : public Platform {
 public:
  NetworkServer* server = nullptr;
  std::atomic<bool> stopped{false};

  const SystemInfo& info() override { return info_; }
  uint64_t uptime_seconds() override { return 4242; }
  bool free_space(uint64_t* filesystem, uint64_t* memory) override {
    *filesystem = 0;
    *memory = 180 * 1024;
    return true;
  }
  void request_reset() override { puts("reset"); }
  void request_stop() override {
    puts("die");
    stopped = true;
    server->request_stop();
  }
  void log(lanot_log_level_t, const char* message) override { printf("log: %s\n", message); }
  void lock() override { mutex_.lock(); }
  void unlock() override { mutex_.unlock(); }

 private:
  // As long as those of a release build
  SystemInfo info_ = {"esp32", "v1.20.0-12-gabcdef0", "v6.1.1", "nodemcu-32s", "ESP-IDF", "v1.20.0-12-gabcdef0",
                      "v1.20.0-12-gabcdef0"};
  std::mutex mutex_;
};

// Answers to DI and RECV as the program for the Nano does.
class FakeNano final : public FakeTalker {
 public:
  bool write(const Bytes& data) override {
    const std::string command(data.begin(), data.end());
    answers.clear();
    if (command.compare(0, 2, "DI") == 0) answers.push_back({1});
    if (command == "RECV") answers.push_back({'1', ' ', '2', '3', ' ', '3', '2', '1', '0'});
    return FakeTalker::write(data);
  }
};

std::string read(const char* path) {
  std::ifstream file(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(file), {});
}

void print_display(const Bytes& picture) {
  printf("display:");
  for (int y = 0; y < 60; y += 10) printf(" |%s|", text_at(picture, 0, y).c_str());
  printf("\n");
}

}  // namespace

int main(int argc, char** argv) {
  ServerOptions options;
  in_addr address = {};
  if (argc != 4 || inet_pton(AF_INET, argv[1], &address) != 1) return 2;
  options.bind_address = ntohl(address.s_addr);
  setvbuf(stdout, nullptr, _IOLBF, 0);

  static SimPlatform platform;
  static RealTimeHal hal;
  static Breadboard breadboard(hal);
  static FakeNano nano;
  hal.i2c[{0, 0x08}] = &nano;
  breadboard.ds1307.set(0, {0x35, 0x33, 0x18, 0x01, 0x28, 0x09, 0x18});
  breadboard.ccs811.registers[0x00] = {0x98};
  breadboard.ccs811.registers[0x02] = {0x01, 0x90, 0x00, 0x07};
  breadboard.ads1115.channels = {100, 200, 300, 26400};
  for (auto& entry : hal.pulses) entry.second = dht_pulses({40, 0, 23, 0, 63});
  for (int gpio = 0; gpio < 64; ++gpio) hal.analog[gpio] = 1234;

  core_init(&platform, &hal);
  if (lanot_register_builtin_modules() != LANOT_OK || lanot_net_register() != LANOT_OK ||
      lanot_ota_register() != LANOT_OK || lanot_drivers_register() != LANOT_OK || register_local_events() != LANOT_OK) {
    return 1;
  }
  static BoardProfile board;
  static DeviceConfig config;
  const std::string board_text = read(argv[2]);
  const std::string config_text = read(argv[3]);
  if (board.parse(board_text.data(), board_text.size(), nullptr) != LANOT_OK) return 1;
  if (config.parse(config_text.data(), config_text.size(), nullptr) != LANOT_OK) return 1;
  static Node root("NodeTest");
  static ModuleManager modules(root);
  if (modules.load(config, board) != LANOT_OK) return 1;

  static Dispatcher dispatcher(root, platform);
  static FakeAuthStore store;
  bool allow_unsigned = false;
  if (config.get("allow_unsigned") != nullptr && !parse_bool(config.get("allow_unsigned"), &allow_unsigned)) return 1;
  dispatcher.auth().begin(store, "a0b1c2d3e4f5", allow_unsigned);
  static FakeNameStore names;
  dispatcher.name().begin(names);
  static NetworkServer server(dispatcher, root, options);
  platform.server = &server;
  // Someone at the serial console sets the test key
  signal(SIGUSR1, [](int) { g_set_key = true; });

  std::thread console([] {
    while (!platform.stopped) {
      if (g_set_key.exchange(false)) {
        FrameParser parser;
        puts(send_datagram(dispatcher, parser, std::string("key ") + kTestKey + "\r\n", Origin::kConsole).c_str());
      }
      sleep_us(10000);
    }
  });
  std::thread events([] {
    if (local_events_interval() == 0) return;
    LocalEvents local_events(platform, root, local_events_interval());
    size_t printed = 0;
    while (!platform.stopped) {
      const uint32_t pause = local_events.step();
      {
        const LockGuard guard(platform);
        const size_t count = picture_count(breadboard.ssd1306);
        if (count != printed) print_display(last_picture(breadboard.ssd1306));
        printed = count;
      }
      sleep_us(pause * 1000ull);
    }
  });
  const bool ok = server.run();
  platform.stopped = true;
  events.join();
  console.join();
  return ok ? 0 : 1;
}
