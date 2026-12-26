// A device without the hardware: the real node tree, dispatcher and HTTP server, with made-up pins and sensors. While its
// setup network is open, everyone counts as a client of that network.
//
//   device_sim                serves HTTP on port 8080
//   device_sim --page <file>  also the web UI, dist/index.html.gz
//   device_sim --setup        starts in setup mode, like a new device, and ends when the setup network closes
//   device_sim --open         on a network, with the setup network opened by hand
//   device_sim --key          has the test key 000102...1e1f instead of none
//   device_sim --unsigned     takes every command while it has no key, as with allow_unsigned = true
//   device_sim --name <name>  has this name instead of none
//   device_sim --schema       prints the body of /schema/v2, for test/schema.json
#include <signal.h>
#include <time.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "prometheus/config.hpp"
#include "prometheus/dispatcher.hpp"
#include "prometheus/modules.hpp"
#include "prometheus/network_server.hpp"
#include "prometheus/schema.hpp"
#include "sim_net.hpp"

using namespace prometheus;

namespace {

double seconds() {
  static timespec first = {};
  timespec now = {};
  clock_gettime(CLOCK_MONOTONIC, &now);
  if (first.tv_sec == 0) first = now;
  return static_cast<double>(now.tv_sec - first.tv_sec) + static_cast<double>(now.tv_nsec - first.tv_nsec) / 1e9;
}

NetworkServer* g_server = nullptr;

void stop(int) {
  if (g_server != nullptr) g_server->request_stop();
}

class SimPlatform final : public Platform {
 public:
  const SystemInfo& info() override { return info_; }
  uint64_t uptime_seconds() override { return static_cast<uint64_t>(seconds()); }
  bool free_space(uint64_t* filesystem, uint64_t* memory) override {
    *filesystem = 900 * 1024;
    *memory = 180 * 1024;
    return true;
  }
  void request_reset() override { log(LANOT_LOG_WARN, "a real device would restart now"); }
  void request_stop() override { stop(0); }
  void log(lanot_log_level_t, const char* message) override { fprintf(stderr, "%s\n", message); }

 private:
  SystemInfo info_ = {"linux", "0.0.0", "v0.0.0", "Simulated device", "lanot", "0.0.0", "0.0.0"};
};

// Forgets everything at the end, so the numbers start at 1 every time.
class MemoryStore final : public AuthStore {
 public:
  AuthRecord record = {};
  bool load(AuthRecord* out) override {
    *out = record;
    return true;
  }
  bool save_key(const uint8_t* key) override {
    record.has_key = key != nullptr;
    if (key != nullptr) memcpy(record.key, key, sizeof record.key);
    return true;
  }
  bool save_counter(uint32_t counter) override {
    record.counter = counter;
    return true;
  }
};

class MemoryNames final : public NameStore {
 public:
  std::string stored;
  void load(char (&name)[kMaxDeviceName + 1]) override { snprintf(name, sizeof name, "%s", stored.c_str()); }
  bool save(const char* name) override {
    stored = name;
    return true;
  }
};

class SimHal final : public Hal {
 public:
  lanot_err_t gpio_mode(int, lanot_gpio_mode_t) override { return LANOT_OK; }
  lanot_err_t gpio_write(int gpio, bool level) override {
    if (gpio < 0 || gpio >= kPins) return LANOT_ERR_INVALID_ARG;
    levels_[gpio] = level;
    return LANOT_OK;
  }
  lanot_err_t gpio_read(int gpio, bool* level) override {
    if (gpio < 0 || gpio >= kPins) return LANOT_ERR_INVALID_ARG;
    *level = levels_[gpio];
    return LANOT_OK;
  }
  lanot_err_t adc_read(int gpio, int32_t* value) override {
    *value = static_cast<int32_t>(2048 + 900 * std::sin(seconds() / 20 + gpio));
    return LANOT_OK;
  }
  void delay_ms(uint32_t milliseconds) override {
    const timespec pause = {static_cast<time_t>(milliseconds / 1000), static_cast<long>(milliseconds % 1000) * 1000000L};
    nanosleep(&pause, nullptr);
  }
  uint32_t millis() override { return static_cast<uint32_t>(seconds() * 1000); }

  // The simulated device has no buses: nothing in its configuration uses one.
  lanot_err_t i2c_open(int, int, int) override { return LANOT_ERR_NOT_SUPPORTED; }
  lanot_err_t i2c_probe(int, uint8_t, uint32_t) override { return LANOT_ERR_NOT_SUPPORTED; }
  lanot_err_t i2c_transfer(const lanot_i2c_t&, const uint8_t*, size_t, uint8_t*, size_t, uint32_t) override {
    return LANOT_ERR_NOT_SUPPORTED;
  }
  lanot_err_t onewire_open(int) override { return LANOT_ERR_NOT_SUPPORTED; }
  lanot_err_t onewire_reset(int, bool*) override { return LANOT_ERR_NOT_SUPPORTED; }
  lanot_err_t onewire_write_bit(int, bool) override { return LANOT_ERR_NOT_SUPPORTED; }
  lanot_err_t onewire_read_bit(int, bool*) override { return LANOT_ERR_NOT_SUPPORTED; }
  lanot_err_t pulse_read(int, uint32_t, uint16_t*, size_t, size_t*) override { return LANOT_ERR_NOT_SUPPORTED; }
  lanot_err_t pixels_write(int, const uint8_t*, size_t) override { return LANOT_ERR_NOT_SUPPORTED; }

 private:
  static constexpr int kPins = 64;
  bool levels_[kPins] = {};
};

// --- Modules with the kinds of methods that the built-in ones do not have -------------------------------------------

lanot_err_t temperature(lanot_node_t*, const lanot_args_t*, lanot_reply_t* reply) {
  lanot_reply_float(reply, static_cast<float>(21.5 + 1.5 * std::sin(seconds() / 30)));
  return LANOT_OK;
}

lanot_err_t humidity(lanot_node_t*, const lanot_args_t*, lanot_reply_t* reply) {
  lanot_reply_int(reply, 43 + static_cast<int>(4 * std::cos(seconds() / 40)));
  return LANOT_OK;
}

lanot_err_t missing(lanot_node_t*, const lanot_args_t*, lanot_reply_t* reply) {
  lanot_reply_none(reply);
  return LANOT_OK;
}

std::string g_text = "hello";
int32_t g_brightness = 40;

lanot_err_t display_text(lanot_node_t*, const lanot_args_t* args, lanot_reply_t* reply) {
  const char* text = lanot_args_str(args, "text");
  if (text != nullptr) g_text = text;
  lanot_reply_str(reply, g_text.c_str());
  return LANOT_OK;
}

lanot_err_t display_brightness(lanot_node_t*, const lanot_args_t* args, lanot_reply_t* reply) {
  int32_t value = g_brightness;
  const lanot_err_t error = lanot_args_int(args, "value", &value);
  if (error != LANOT_OK && error != LANOT_ERR_NOT_FOUND) return error;
  if (value < 0 || value > 100) return LANOT_ERR_INVALID_ARG;
  g_brightness = value;
  lanot_reply_int(reply, value);
  return LANOT_OK;
}

lanot_err_t display_clear(lanot_node_t*, const lanot_args_t*, lanot_reply_t*) {
  g_text.clear();
  return LANOT_OK;
}

lanot_err_t buzzer_beep(lanot_node_t*, const lanot_args_t* args, lanot_reply_t* reply) {
  int32_t frequency = 0;
  const lanot_err_t error = lanot_args_int(args, "frequency", &frequency);
  if (error != LANOT_OK) return error;
  lanot_reply_str(reply, "beep");
  return LANOT_OK;
}

const lanot_command_t kClimate[] = {
    {"temperature", "t", true, LANOT_OPEN, temperature, LANOT_READ, LANOT_TYPE_FLOAT, "\xc2\xb0" "C", nullptr},
    {"humidity", "h", true, LANOT_OPEN, humidity, LANOT_READ, LANOT_TYPE_INT, "%", nullptr},
    {"dew_point", "d", true, LANOT_OPEN, missing, LANOT_READ, LANOT_TYPE_FLOAT, "\xc2\xb0" "C", nullptr},
    LANOT_COMMAND_END};

const lanot_arg_t kTextArgs[] = {{"text", LANOT_TYPE_STRING, false, nullptr}, LANOT_ARG_END};
const lanot_arg_t kBrightnessArgs[] = {{"value", LANOT_TYPE_INT, false, "%"}, LANOT_ARG_END};
const lanot_command_t kDisplay[] = {
    {"text", "t", true, LANOT_OPEN, display_text, LANOT_WRITE, LANOT_TYPE_STRING, nullptr, kTextArgs},
    {"brightness", "b", true, LANOT_OPEN, display_brightness, LANOT_WRITE, LANOT_TYPE_INT, "%", kBrightnessArgs},
    {"clear", "c", false, LANOT_OPEN, display_clear, LANOT_ACTION, LANOT_TYPE_NONE, nullptr, nullptr},
    LANOT_COMMAND_END};

const lanot_arg_t kBeepArgs[] = {{"frequency", LANOT_TYPE_INT, true, "Hz"},
                                 {"duration", LANOT_TYPE_INT, false, "ms"},
                                 {"repeat", LANOT_TYPE_BOOL, false, nullptr},
                                 LANOT_ARG_END};
const lanot_command_t kBuzzer[] = {
    {"beep", "b", true, LANOT_OPEN, buzzer_beep, LANOT_ACTION, LANOT_TYPE_STRING, nullptr, kBeepArgs}, LANOT_COMMAND_END};

const char kConfig[] = R"(device = simulated

[Led blue_led]
prefix = b
pin = gpio2

[Led red_led]
prefix = r
pin = gpio4
state = true

[Digital door]
prefix = o
pin = gpio5

[Adc light]
prefix = a
pin = gpio36

[Network net]
prefix = w
)";

std::string read_file(const char* path) {
  std::string data;
  FILE* file = fopen(path, "rb");
  if (file == nullptr) {
    perror(path);
    exit(1);
  }
  char part[4096];
  for (size_t count = 0; (count = fread(part, 1, sizeof part, file)) > 0;) data.append(part, count);
  fclose(file);
  return data;
}

void add(Node& parent, const char* prefix, const char* name, Node& node) {
  if (parent.register_child(prefix, name, node) != LANOT_OK) abort();
}

}  // namespace

int main(int argc, char** argv) {
  bool print_schema = false;
  static bool setup = false;
  bool open = false;
  bool allow_unsigned = false;
  static MemoryStore store;
  static MemoryNames names;
  static std::string page;
  for (int i = 1; i < argc; ++i) {
    if (strcmp(argv[i], "--schema") == 0) {
      print_schema = true;
    } else if (strcmp(argv[i], "--setup") == 0) {
      setup = true;
    } else if (strcmp(argv[i], "--key") == 0) {
      store.record.has_key = true;
      for (size_t n = 0; n < kDeviceKeySize; ++n) store.record.key[n] = static_cast<uint8_t>(n);
    } else if (strcmp(argv[i], "--unsigned") == 0) {
      allow_unsigned = true;
    } else if (strcmp(argv[i], "--name") == 0 && i + 1 < argc) {
      names.stored = argv[++i];
    } else if (strcmp(argv[i], "--open") == 0) {
      open = true;
    } else if (strcmp(argv[i], "--page") == 0 && i + 1 < argc) {
      page = read_file(argv[++i]);
    } else {
      fprintf(stderr, "unknown argument %s\n", argv[i]);
      return 2;
    }
  }
  static SimPlatform platform;
  static SimHal hal;
  core_init(&platform, &hal);
  if (lanot_register_builtin_modules() != LANOT_OK || lanot_net_register() != LANOT_OK) return 1;

  static Node root("Simulated");
  static ModuleManager modules(root);
  static DeviceConfig config;
  if (config.parse(kConfig, strlen(kConfig), nullptr) != LANOT_OK) return 1;
  if (modules.load(config, BoardProfile()) != LANOT_OK) return 1;
  static Node climate("Climate", kClimate);
  static Node display("Display", kDisplay);
  static Node buzzer("Buzzer", kBuzzer);
  add(root, "c", "climate", climate);
  add(root, "d", "display", display);
  add(root, "z", "buzzer", buzzer);

  static Dispatcher dispatcher(root, platform);
  dispatcher.auth().begin(store, "a0b1c2d3e4f5", allow_unsigned);
  dispatcher.name().begin(names);
  if (print_schema) {
    class : public TextSink {
      void write(const char* data, size_t length) override { fwrite(data, 1, length, stdout); }
    } sink;
    write_extended_schema(dispatcher, sink);
    printf("\n");
    return 0;
  }

  ServerOptions options;
  options.udp_port = options.tcp_port = -1;
  options.page = {reinterpret_cast<const unsigned char*>(page.data()), page.size()};
  options.is_setup_client = [](uint32_t, uint32_t) {
    lanot_net_status_t status;
    return lanot_net_get_status(&status) == LANOT_OK && status.setup_open;
  };
  static NetworkServer server(dispatcher, root, options);
  g_server = &server;
  signal(SIGINT, stop);
  signal(SIGTERM, stop);

  lanot_net_config_t net = {};
  net.callback = [](void*, lanot_net_event_t event) {
    // Whoever used the setup network cannot reach a real device after this
    if (event == LANOT_NET_EVENT_SETUP_CLOSED && setup) stop(0);
  };
  sim_net_start(net, !setup);
  if (open && lanot_net_open_setup() != LANOT_OK) return 1;
  bool running = server.start();
  while (running && !server.stop_requested()) {
    sim_net_advance();
    running = server.run_once(200);
  }
  server.stop();
  return running ? 0 : 1;
}
