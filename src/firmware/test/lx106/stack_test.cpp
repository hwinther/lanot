// How much stack, and heap, the commands and the updates of the display take on ESP8266, with everything in nodetest.esp8266.conf
// connected. The fakes run on a stack of their own, so only the code of the firmware counts. What is below it on the chip
// is not in here: the Hal, the console and the sockets, and what an interrupt puts on the stack of a task.
#include <malloc.h>

#include <cstdio>
#include <cstring>

#include "check.hpp"
#include "fake_devices.hpp"
#include "lanot/lanot_drivers.h"
#include "prometheus/command_table.hpp"
#include "prometheus/local_events.hpp"
#include "prometheus_ota/update_source.hpp"

using namespace prometheus;

// The address of updates is the real one, the rest of "Ota" is not in here
lanot_err_t lanot_ota_set_source(const char*) { return LANOT_FAIL; }
lanot_ota_start_t lanot_ota_start(void) { return LANOT_OTA_NO_SOURCE; }
void lanot_ota_get_status(lanot_ota_status_t* status) { *status = {}; }
bool lanot_ota_on_trial(void) { return false; }

extern "C" void call_on_stack(void* top, void (*function)(void*), void* argument);

namespace {

alignas(16) uint8_t other_stack[64 * 1024];

size_t heap_of_fakes = 0;

template <typename Function>
void elsewhere(Function function) {
  const size_t before = mallinfo().uordblks;
  call_on_stack(other_stack + sizeof other_stack, [](void* argument) { (*static_cast<Function*>(argument))(); },
                &function);
  heap_of_fakes += mallinfo().uordblks - before;
}

FakeHal devices;

class Hal2 : public Hal {
 public:
#define FORWARD(name, parameters, arguments)              \
  lanot_err_t name parameters override {                  \
    lanot_err_t result = LANOT_FAIL;                      \
    elsewhere([&] { result = devices.name arguments; });  \
    return result;                                        \
  }
  FORWARD(gpio_mode, (int gpio, lanot_gpio_mode_t mode), (gpio, mode))
  FORWARD(gpio_write, (int gpio, bool level), (gpio, level))
  FORWARD(gpio_read, (int gpio, bool* level), (gpio, level))
  FORWARD(adc_read, (int gpio, int32_t* value), (gpio, value))
  FORWARD(i2c_open, (int bus, int sda, int scl), (bus, sda, scl))
  FORWARD(i2c_probe, (int bus, uint8_t address, uint32_t timeout), (bus, address, timeout))
  FORWARD(i2c_transfer, (const lanot_i2c_t& device, const uint8_t* out, size_t out_length, uint8_t* in, size_t in_length,
                         uint32_t timeout), (device, out, out_length, in, in_length, timeout))
  FORWARD(onewire_open, (int gpio), (gpio))
  FORWARD(onewire_reset, (int gpio, bool* present), (gpio, present))
  FORWARD(onewire_write_bit, (int gpio, bool bit), (gpio, bit))
  FORWARD(onewire_read_bit, (int gpio, bool* bit), (gpio, bit))
  FORWARD(pulse_read, (int gpio, uint32_t low, uint16_t* lengths, size_t capacity, size_t* count),
          (gpio, low, lengths, capacity, count))
  FORWARD(pixels_write, (int gpio, const uint8_t* data, size_t length), (gpio, data, length))
#undef FORWARD
  void delay_ms(uint32_t milliseconds) override { devices.clock_ms += milliseconds; }
  uint32_t millis() override { return devices.clock_ms; }
};

class QuietPlatform : public Platform {
 public:
  const SystemInfo& info() override { return info_; }
  uint64_t uptime_seconds() override { return 4242; }
  bool free_space(uint64_t* filesystem, uint64_t* memory) override {
    *filesystem = 1;
    *memory = 20000;
    return true;
  }
  void request_reset() override {}
  void request_stop() override {}
  void log(lanot_log_level_t, const char*) override {}

 private:
  SystemInfo info_ = {"esp8266", "1", "1", "board", "lanot", "1", "1"};
};

// As the buffer of a server
class CopySink : public TextSink {
 public:
  using TextSink::write;
  void write(const char* data, size_t length) override {
    if (length > sizeof text - used) length = sizeof text - used;
    memcpy(text + used, data, length);
    used += length;
  }
  char text[1088];
  size_t used = 0;
};

// The first number is saved, so that this is in the depth too. What NVS itself takes is not
class SilentStore : public AuthStore {
 public:
  bool load(AuthRecord* record) override {
    *record = {};
    record->has_key = true;
    return true;
  }
  bool save_key(const uint8_t*) override { return true; }
  bool save_counter(uint32_t) override { return true; }
};

class SilentNames : public NameStore {
 public:
  void load(char (&name)[kMaxDeviceName + 1]) override { name[0] = '\0'; }
  bool save(const char*) override { return true; }
};

class SilentSources : public ota::SourceStore {
 public:
  void load(char (&url)[ota::kMaxSourceUrl]) override { url[0] = '\0'; }
  bool save(const char*) override { return true; }
};
constexpr ota::SourceRules kSourceRules = {ota::Scheme::kHttp, "esp8266", "lanot-pcb-rev-c"};
ota::UpdateSource source(kSourceRules);

constexpr char kDevice[] = "a0b1c2d3e4f5";
constexpr uint8_t kNoKey[kDeviceKeySize] = {};
uint32_t number = 0;

// Adds `_n` and `_mac` to the arguments. A new number that makes the device write every time
void sign(char* arguments, size_t size, const char* command) {
  number += Authenticator::kReserve;
  size_t used = strlen(arguments);
  used += static_cast<size_t>(snprintf(arguments + used, size - used, "%s_n=%u", used == 0 ? "" : "&",
                                       static_cast<unsigned>(number)));
  static Args args;
  CHECK(args.parse(arguments, used));
  uint8_t mac[HmacSha256::kSize];
  sign_command(kNoKey, kDevice, command, args, mac);
  used += static_cast<size_t>(snprintf(arguments + used, size - used, "&_mac="));
  for (const uint8_t byte : mac) used += static_cast<size_t>(snprintf(arguments + used, size - used, "%02x", byte));
}

constexpr size_t kPainted = 12 * 1024;
constexpr uint32_t kPaint = 0xa5c3a5c3;

// Bytes of stack that the function used
template <typename Function>
size_t depth(Function function) {
  uint32_t* stack;
  asm volatile("mov %0, a1" : "=a"(stack));
  volatile uint32_t* const top = stack - 16;  // below what this function has itself
  volatile uint32_t* const bottom = top - kPainted / 4;
  for (volatile uint32_t* p = bottom; p < top; ++p) *p = kPaint;
  function();
  const volatile uint32_t* p = bottom;
  while (p < top && *p == kPaint) ++p;
  return static_cast<size_t>(reinterpret_cast<const volatile char*>(stack) - reinterpret_cast<const volatile char*>(p));
}

struct Deepest {
  size_t bytes = 0;
  char what[96] = "";
  void add(size_t depth, const char* name) {
    if (depth <= bytes) return;
    bytes = depth;
    snprintf(what, sizeof what, "%s", name);
  }
};

const char* sample(lanot_type_t type) {
  switch (type) {
    case LANOT_TYPE_BOOL: return "true";
    case LANOT_TYPE_FLOAT: return "1.5";
    case LANOT_TYPE_INT: return "1";
    default: return "Hello";
  }
}

bool setup_network(SetupNetwork* out) {
  snprintf(out->name, sizeof out->name, "%s", "lanot-abcdef0123456789abcdef0123");
  snprintf(out->password, sizeof out->password, "%s", "abcdefghijklmnop");
  snprintf(out->address, sizeof out->address, "%s", "192.168.4.1:8080");
  return true;
}
bool no_setup(SetupNetwork*) { return false; }

DeviceConfig config;
BoardProfile board;

}  // namespace

const char* lanot_ota_change_source(const char* url) { return source.change(url); }
const char* lanot_ota_describe_source(void) { return source.describe(); }

int main() {
  static QuietPlatform platform;
  static Hal2 hal;
  core_init(&platform, &hal);
  Breadboard breadboard(devices);
  lanot_register_builtin_modules();
  lanot_drivers_register();
  register_local_events();
  lanot_ota_register();
  static SilentSources sources;
  source.begin(sources);

  static const char kConf[] =
      "[Adc adc1]\nprefix = a\npin = adc0\n[Led led]\nprefix = b\npin = led0\n[SSD1306 ssd]\nprefix = ss\n"
      "[DS1307 ds1307]\nprefix = ds\n[Ccs811 ccs811]\nprefix = cc\n[ADS1115 ads]\nprefix = ad\n[NanoI2C nano]\nprefix = na\n"
      "[Bmp280 bmp280]\nprefix = bm\n[Hdc1080 hdc1080]\nprefix = hd\n[Dht11 dht11]\nprefix = d\npin = dht0\n"
      "[Dht22 dht22]\nprefix = e\npin = dht0\n[Ds18x20 dsb]\nprefix = s\npin = ow0\n"
      "[NeoPixel neopixel]\nprefix = p\npin = np0\n[MAX7219 max]\nprefix = ma\ncount = 4\n[LocalEvents events]\n[Ota ota]\nprefix = o\n";
  static const BoardPin kPins[] = {{"led0", 2}, {"adc0", 17}, {"i2c0.sda", 4}, {"i2c0.scl", 5}, {"dht0", 12}, {"ow0", 13},
                                   {"np0", 14}, {"spi0.sck", 20}, {"spi0.mosi", 21}, {"spi0.cs", 22}};
  CHECK_EQ(config.parse(kConf, strlen(kConf), nullptr), LANOT_OK);
  CHECK_EQ(board.load("large", kPins, sizeof kPins / sizeof kPins[0]), LANOT_OK);
  Node root("Test");
  ModuleManager modules(root);
  lanot_err_t loaded = LANOT_FAIL;
  const size_t heap = mallinfo().uordblks;
  const size_t loading = depth([&] { loaded = modules.load(config, board); });
  const size_t heap_of_drivers = mallinfo().uordblks - heap - heap_of_fakes;
  CHECK_EQ(loaded, LANOT_OK);

  static Dispatcher dispatcher(root, platform);
  static SilentStore store;
  dispatcher.auth().begin(store, kDevice);
  static SilentNames names;
  dispatcher.name().begin(names);
  JsonApi api(dispatcher);
  Deepest http;
  Deepest text;
  Deepest core;
  Deepest core_text;
  const size_t count = dispatcher.table().size();
  CHECK(count > 25);
  for (size_t i = 0; i < count; ++i) {
    const CommandEntry& entry = dispatcher.table()[i];
    char target[512];
    char arguments[256] = "";
    char plain[128] = "";
    const size_t length = entry.url(target, sizeof target);
    for (const lanot_arg_t* arg = entry.command->args; arg != nullptr && arg->name != nullptr; ++arg) {
      const size_t used = strlen(arguments);
      snprintf(arguments + used, sizeof arguments - used, "%s%s=%s", used == 0 ? "" : "&", arg->name, sample(arg->type));
      const size_t plain_used = strlen(plain);
      snprintf(plain + plain_used, sizeof plain - plain_used, "%s%s=%s", plain_used == 0 ? "" : ";", arg->name,
               sample(arg->type));
    }
    for (const bool with_arguments : {false, true}) {
      if (with_arguments && arguments[0] == '\0') continue;
      // Signed whether it is needed or not, and checked only when it is
      if (!with_arguments) {
        target[length] = '\0';
      } else {
        sign(arguments, sizeof arguments, entry.key);
        snprintf(target + length, sizeof target - length, "?%s", arguments);
      }
      static CopySink sink;
      sink.used = 0;
      HttpStatus status = HttpStatus::kNotFound;
      const size_t bytes = depth([&] { status = api.handle(target, strlen(target), sink); });
      const bool refused = !with_arguments && entry.command->auth != LANOT_OPEN && entry.command->auth != LANOT_SIGNED_ARGS;
      CHECK(status == (refused ? HttpStatus::kForbidden : HttpStatus::kOk));
      http.add(bytes, target);
      const bool of_core = strcmp(entry.node->class_name(), "Adc") == 0 || strcmp(entry.node->class_name(), "Led") == 0;
      if (of_core) core.add(bytes, target);

      static Args args;
      sink.used = 0;
      if (!args.parse(with_arguments ? plain : "", with_arguments ? strlen(plain) : 0)) continue;
      const size_t text_bytes = depth([&] {
        Reply reply(sink, ReplyFormat::kText);
        dispatcher.handle(entry.key, strlen(entry.key), args, reply, Origin::kConsole);
      });
      text.add(text_bytes, target);
      if (of_core) core_text.add(text_bytes, target);
    }
  }

  // Commands that need a signature and do little themselves: a good one, a wrong one, and one without
  Deepest checking;
  size_t refusing = 0;
  {
    char arguments[256] = "";
    sign(arguments, sizeof arguments, "reset");
    char target[300];
    snprintf(target, sizeof target, "reset?%s", arguments);
    static CopySink sink;
    HttpStatus status = HttpStatus::kNotFound;
    checking.add(depth([&] { status = api.handle(target, strlen(target), sink); }), "signed reset over HTTP");
    CHECK(status == HttpStatus::kOk);
    snprintf(arguments, sizeof arguments, "%s", "");
    sign(arguments, sizeof arguments, "die");
    snprintf(target, sizeof target, "reset?%s", arguments);
    sink.used = 0;
    checking.add(depth([&] { status = api.handle(target, strlen(target), sink); }), "reset with a wrong signature");
    CHECK(status == HttpStatus::kForbidden);
    sink.used = 0;
    refusing = depth([&] { status = api.handle("reset", 5, sink); });
    CHECK(status == HttpStatus::kForbidden);
  }

  size_t naming = 0;
  {
    char arguments[256] = "value=Bl\xc3\xa5" "b\xc3\xa6rst\xc3\xb8 ved \xc3\xb8stre vindu, andre etasje 1234";  // as long as it can be
    sign(arguments, sizeof arguments, "name");
    char target[300];
    snprintf(target, sizeof target, "name?%s", arguments);
    static CopySink sink;
    HttpStatus status = HttpStatus::kNotFound;
    naming = depth([&] { status = api.handle(target, strlen(target), sink); });
    CHECK(status == HttpStatus::kOk);
    CHECK(sink.used == 15 && memcmp(sink.text, "{\"value\": \"ok\"}", 15) == 0);
  }

  size_t moving = 0;
  {
    char arguments[420] = "url=http://hub.example/";  // as long as it can be
    size_t used = strlen(arguments);
    while (used < 4 + ota::kMaxSourceUrl - 1) arguments[used++] = 'x';
    arguments[used] = '\0';
    sign(arguments, sizeof arguments, "ou");
    char target[480];
    snprintf(target, sizeof target, "api/ota/source?%s", arguments);
    static CopySink sink;
    HttpStatus status = HttpStatus::kNotFound;
    moving = depth([&] { status = api.handle(target, strlen(target), sink); });
    CHECK(status == HttpStatus::kOk);
    CHECK(sink.used == 15 && memcmp(sink.text, "{\"value\": \"ok\"}", 15) == 0);
    CHECK_EQ(strlen(source.url()), ota::kMaxSourceUrl - 1);
  }

  // Everything is lost and found again
  Deepest rescan;
  devices.i2c.clear();
  devices.onewire.clear();
  devices.pulses.clear();
  for (const char* what : {"first", "all removed"}) rescan.add(depth([&] { modules.rescan(); }), what);
  Breadboard again(devices);
  rescan.add(depth([&] { modules.rescan(); }), "all added");
  CHECK_EQ(modules.status(2), LANOT_OK);

  // An hour of the display, and the setup network with its QR code
  Deepest events;
  Deepest code;
  static LocalEvents values(platform, root, 300000, no_setup);
  static LocalEvents joining(platform, root, 300000, setup_network);
  for (uint32_t time = 0; time < 3600 * 1000;) {
    uint32_t wait = 0;
    events.add(depth([&] { wait = values.step(); }), "values");
    time += wait;
    devices.clock_ms += wait;
  }
  for (int i = 0; i < 50; ++i) {
    uint32_t wait = 0;
    code.add(depth([&] { wait = joining.step(); }), "setup network");
    devices.clock_ms += wait;
  }

  printf("%zu bytes of heap for the devices\n", heap_of_drivers);
  printf("Bytes of stack\n");
  printf("%5zu starting all modules\n", loading);
  printf("%5zu deepest over HTTP: %s\n", http.bytes, http.what);
  printf("%5zu the same without the drivers: %s\n", core.bytes, core.what);
  printf("%5zu deepest as text, the console: %s\n", text.bytes, text.what);
  printf("%5zu the same without the drivers: %s\n", core_text.bytes, core_text.what);
  printf("%5zu checking a signature: %s\n", checking.bytes, checking.what);
  printf("%5zu giving the device a name, signed\n", naming);
  printf("%5zu giving it another address for updates, signed\n", moving);
  printf("%5zu refusing a command without one\n", refusing);
  printf("%5zu rescan: %s\n", rescan.bytes, rescan.what);
  printf("%5zu sensor values on the display\n", events.bytes);
  printf("%5zu setup network on the display\n", code.bytes);
  // The tasks have 6144, 4096 and 3072. The rest is for what is not in here
  CHECK(http.bytes < 4096);
  CHECK(checking.bytes < http.bytes);
  CHECK(naming < http.bytes);
  CHECK(moving < http.bytes);
  CHECK(rescan.bytes < 4096);
  CHECK(text.bytes < 3072);
  CHECK(events.bytes < 2560);
  CHECK(code.bytes < 2560);
  return check::report();
}
