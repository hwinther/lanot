// The state machine against a fake radio, and the commands against a fake lanot_net.h.
#include <cstdio>
#include <string>
#include <vector>

#include "lanot/lanot_net.h"
#include "net_machine.hpp"
#include "net_text.hpp"
#include "prometheus/dispatcher.hpp"
#include "prometheus/modules.hpp"

using namespace prometheus;
using namespace prometheus::net;

static int checks = 0;
static int failures = 0;

static void check(bool ok, int line, const char* text) {
  ++checks;
  if (ok) return;
  ++failures;
  printf("line %d: FAILED: %s\n", line, text);
}
#define CHECK(condition) check((condition), __LINE__, #condition)

// --- State machine ---

struct FakeRadio : Radio {
  bool station = false;
  bool setup = false;
  bool can_connect = true;
  int disconnects = 0;
  std::vector<std::string> attempts;
  std::string stored;
  std::vector<lanot_net_event_t> events;

  void set_radio(bool want_station, bool want_setup) override {
    station = want_station;
    setup = want_setup;
  }
  bool connect(const Credentials& credentials) override {
    CHECK(station);
    attempts.push_back(credentials.ssid);
    return can_connect;
  }
  void disconnect() override { ++disconnects; }
  void store(const Credentials* credentials) override { stored = credentials != nullptr ? credentials->ssid : ""; }
  void notify(lanot_net_event_t event) override { events.push_back(event); }
};

static Credentials credentials_for(const char* ssid) {
  Credentials credentials;
  CHECK(make_credentials(ssid, "test-only-value", &credentials));
  return credentials;
}

struct Fixture {
  FakeRadio radio;
  Machine machine;
  int64_t now = 1000;
  explicit Fixture(int64_t window = 300000) : machine(radio, window) {}

  void start(const char* ssid) {
    if (ssid == nullptr) {
      machine.start(nullptr, now);
      return;
    }
    const Credentials stored = credentials_for(ssid);
    machine.start(&stored, now);
  }
  // Moves the clock to the next deadline.
  void advance() {
    CHECK(machine.next() != Machine::kNever);
    now = machine.next();
    machine.tick(now);
  }
  // Runs for a while; every attempt to connect ends with `error`.
  void run_failing(int64_t duration, lanot_net_error_t error = LANOT_NET_ERROR_NOT_FOUND) {
    const int64_t end = now + duration;
    size_t seen = 0;
    while (true) {
      if (radio.attempts.size() != seen) {
        seen = radio.attempts.size();
        machine.on_disconnected(error, now);
      }
      if (machine.next() > end) break;
      advance();
    }
    now = end;
  }
  bool last_event(lanot_net_event_t event) const { return !radio.events.empty() && radio.events.back() == event; }
};

static void test_first_boot() {
  Fixture f;
  f.start(nullptr);
  CHECK(f.radio.setup && !f.radio.station);
  CHECK(f.machine.mode() == LANOT_NET_SETUP && f.machine.setup_open());
  CHECK(f.last_event(LANOT_NET_EVENT_SETUP_OPENED));

  f.machine.set_credentials(credentials_for("home"), f.now);
  CHECK(f.radio.attempts.empty());  // the answer goes out first
  CHECK(f.radio.stored.empty());
  f.advance();
  CHECK(f.radio.attempts.size() == 1 && f.radio.attempts[0] == "home");
  CHECK(f.machine.mode() == LANOT_NET_CONNECTING && f.radio.setup);

  f.machine.on_connected(f.now);
  CHECK(f.machine.mode() == LANOT_NET_CONNECTED);
  CHECK(f.radio.stored == "home");
  CHECK(f.last_event(LANOT_NET_EVENT_UP));
  CHECK(f.radio.setup && !f.machine.setup_open());  // still there to show the address, but closed to changes
  f.advance();
  CHECK(!f.radio.setup && f.radio.station);
  CHECK(f.last_event(LANOT_NET_EVENT_SETUP_CLOSED));
  CHECK(f.machine.next() == Machine::kNever);
}

static void test_window_closes() {
  Fixture f;
  f.start(nullptr);
  f.now += 200000;
  f.machine.on_setup_client(true, f.now);  // someone joins, the window starts again
  f.now += 200000;
  f.machine.tick(f.now);
  CHECK(f.radio.setup);
  f.advance();
  CHECK(!f.radio.setup && !f.radio.station);
  CHECK(f.machine.mode() == LANOT_NET_OFF && f.machine.next() == Machine::kNever);
  f.machine.open_setup(f.now);  // the button
  CHECK(f.radio.setup && f.machine.mode() == LANOT_NET_SETUP);

  Fixture forever(Machine::kNever);
  forever.start(nullptr);
  CHECK(forever.machine.next() == Machine::kNever);
}

static void test_wrong_credentials_in_setup() {
  Fixture f;
  f.start(nullptr);
  f.machine.set_credentials(credentials_for("typo"), f.now);
  f.run_failing(60000, LANOT_NET_ERROR_AUTH);
  CHECK(f.radio.attempts.size() == Machine::kTrialAttempts);
  CHECK(f.radio.stored.empty());
  CHECK(f.machine.mode() == LANOT_NET_SETUP && f.machine.setup_open());
  CHECK(f.machine.error() == LANOT_NET_ERROR_AUTH && f.machine.active() == nullptr);
  CHECK(!f.radio.station);
}

static void test_boot_with_credentials() {
  Fixture f;
  f.start("home");
  CHECK(f.radio.station && !f.radio.setup && f.radio.attempts.size() == 1);
  CHECK(f.machine.mode() == LANOT_NET_CONNECTING);
  f.machine.on_connected(f.now);
  CHECK(f.radio.stored.empty());  // nothing new to write
  CHECK(f.radio.events.size() == 1 && f.last_event(LANOT_NET_EVENT_UP));
}

static void test_fallback() {
  Fixture f;
  f.start("home");
  f.run_failing(16000);  // 1 + 2 + 4 + 8 seconds
  CHECK(f.radio.attempts.size() == Machine::kFallbackAttempts);
  CHECK(f.radio.setup && f.machine.mode() == LANOT_NET_SETUP);

  // It keeps trying once a minute, unless someone is using the setup network.
  f.run_failing(120000);
  CHECK(f.radio.attempts.size() == Machine::kFallbackAttempts + 2);
  f.machine.on_setup_client(true, f.now);
  f.run_failing(120000);
  CHECK(f.radio.attempts.size() == Machine::kFallbackAttempts + 2);
  f.machine.on_setup_client(false, f.now);

  f.run_failing(3600000);
  CHECK(!f.radio.setup && f.machine.mode() == LANOT_NET_CONNECTING);  // only one window by itself
  int opened = 0;
  for (const lanot_net_event_t event : f.radio.events) opened += event == LANOT_NET_EVENT_SETUP_OPENED;
  CHECK(opened == 1);

  while (f.machine.next() != Machine::kNever && f.radio.attempts.back() == "home") {
    const size_t before = f.radio.attempts.size();
    f.advance();
    if (f.radio.attempts.size() > before) break;
  }
  f.machine.on_connected(f.now);
  CHECK(f.machine.mode() == LANOT_NET_CONNECTED);
}

static void test_fallback_recovers() {
  Fixture f;
  f.start("home");
  f.run_failing(16000);
  CHECK(f.radio.setup);
  f.advance();  // the network is back
  f.machine.on_connected(f.now);
  f.advance();
  CHECK(!f.radio.setup && f.machine.mode() == LANOT_NET_CONNECTED);
}

static void test_lost_connection() {
  Fixture f;
  f.start("home");
  f.machine.on_connected(f.now);
  f.machine.on_disconnected(LANOT_NET_ERROR_OTHER, f.now);
  CHECK(f.last_event(LANOT_NET_EVENT_DOWN) && f.machine.mode() == LANOT_NET_CONNECTING);
  f.run_failing(3600000);
  CHECK(!f.radio.setup);  // an outage must not open the setup network
  CHECK(f.radio.attempts.size() > 50 && f.radio.attempts.size() < 75);

  Fixture lost;
  lost.start("home");
  lost.machine.on_connected(lost.now);
  lost.machine.on_address_lost(lost.now);
  CHECK(lost.radio.disconnects == 1 && lost.last_event(LANOT_NET_EVENT_DOWN));
  lost.machine.on_disconnected(LANOT_NET_ERROR_OTHER, lost.now);  // from its own disconnect
  CHECK(lost.radio.events.size() == 2);
}

static void test_timeout_and_broken_radio() {
  Fixture f;
  f.start("home");
  f.advance();
  CHECK(f.radio.disconnects == 1 && f.machine.error() == LANOT_NET_ERROR_TIMEOUT);
  f.machine.on_connected(f.now);  // too late
  CHECK(f.machine.mode() == LANOT_NET_CONNECTING);

  Fixture broken;
  broken.radio.can_connect = false;
  broken.start("home");
  CHECK(broken.machine.error() == LANOT_NET_ERROR_OTHER && broken.machine.next() > broken.now);
}

static void test_change_while_connected() {
  Fixture f;
  f.start("home");
  f.machine.on_connected(f.now);
  f.machine.set_credentials(credentials_for("other"), f.now);
  CHECK(f.radio.disconnects == 1 && f.last_event(LANOT_NET_EVENT_DOWN));
  f.machine.on_disconnected(LANOT_NET_ERROR_OTHER, f.now);  // from its own disconnect
  f.advance();
  CHECK(f.radio.attempts.back() == "other");
  for (int i = 0; i < Machine::kTrialAttempts; ++i) {
    f.machine.on_disconnected(LANOT_NET_ERROR_NOT_FOUND, f.now);
    f.advance();
  }
  CHECK(f.radio.attempts.back() == "home" && !f.radio.setup);
  CHECK(f.radio.stored.empty());
  f.machine.on_connected(f.now);
  CHECK(f.machine.mode() == LANOT_NET_CONNECTED);
}

static void test_forget_and_button() {
  Fixture f;
  f.start("home");
  f.machine.on_connected(f.now);
  f.radio.stored = "home";
  f.machine.open_setup(f.now);
  CHECK(f.radio.station && f.radio.setup && f.machine.setup_open());
  CHECK(f.machine.mode() == LANOT_NET_CONNECTED);
  f.machine.on_disconnected(LANOT_NET_ERROR_OTHER, f.now);
  f.advance();
  f.machine.on_connected(f.now);
  CHECK(f.machine.setup_open());  // a reconnect does not close what the user opened

  f.machine.forget(f.now);
  CHECK(f.radio.stored.empty() && f.machine.active() == nullptr);
  CHECK(f.radio.setup && !f.radio.station && f.machine.mode() == LANOT_NET_SETUP);
  f.advance();
  CHECK(f.machine.mode() == LANOT_NET_OFF);
}

// --- Text ---

static void test_text() {
  Credentials credentials;
  const std::string hex(64, 'a');
  CHECK(make_credentials("x", nullptr, &credentials) && credentials.password[0] == '\0');
  CHECK(make_credentials(std::string(32, 's').c_str(), std::string(63, 'p').c_str(), &credentials));
  CHECK(make_credentials("x", hex.c_str(), &credentials) && hex == credentials.password);
  CHECK(!make_credentials("x", std::string(64, 'p').c_str(), &credentials));
  CHECK(!make_credentials("x", std::string(65, 'a').c_str(), &credentials));
  CHECK(!make_credentials("x", "seven77", &credentials));
  CHECK(!make_credentials("", "", &credentials) && !make_credentials(nullptr, "", &credentials));
  CHECK(!make_credentials(std::string(33, 's').c_str(), "", &credentials));

  char hostname[LANOT_NET_HOSTNAME_SIZE];
  const auto host = [&](const std::string& name) {
    make_hostname(name.c_str(), hostname);
    return std::string(hostname);
  };
  CHECK(host("NodeTest") == "nodetest");
  CHECK(host("--Living  room_1!") == "living-room-1");
  CHECK(host("") == "lanot" && host("\xc3\xa6") == "lanot");
  CHECK(host(std::string(80, 'a')) == std::string(32, 'a'));
  CHECK(host(std::string(31, 'a') + "-b") == std::string(31, 'a'));

  char ssid[LANOT_NET_SSID_SIZE];
  const uint8_t mac[6] = {1, 2, 3, 0x0a, 0xbc, 0xde};
  make_setup_ssid("nodetest", mac, ssid);
  CHECK(std::string(ssid) == "nodetest-0abcde");
  make_setup_ssid(std::string(80, 'a').c_str(), mac, ssid);
  CHECK(std::string(ssid) == std::string(25, 'a') + "-0abcde");

  const uint8_t random[kSetupPasswordLength] = {0, 1, 2, 31, 32, 63, 64, 95, 128, 200, 254, 255};
  char password[kSetupPasswordLength + 1];
  make_setup_password(random, password);
  CHECK(std::string(password).size() == kSetupPasswordLength);
  CHECK(password[0] == 'a' && password[3] == '9' && password[4] == 'a' && password[11] == '9');
  CHECK(make_credentials("x", password, &credentials));
}

// --- Commands ---

static lanot_net_status_t fake_status;
static std::string set_ssid;
static std::string set_password;
static int forgotten = 0;

lanot_err_t lanot_net_get_status(lanot_net_status_t* status) {
  *status = fake_status;
  return LANOT_OK;
}
lanot_err_t lanot_net_set_credentials(const char* ssid, const char* password) {
  Credentials credentials;
  if (!make_credentials(ssid, password, &credentials)) return LANOT_ERR_INVALID_ARG;
  set_ssid = credentials.ssid;
  set_password = credentials.password;
  return LANOT_OK;
}
lanot_err_t lanot_net_forget(void) {
  ++forgotten;
  return LANOT_OK;
}
static int setups = 0;
static lanot_err_t setup_result = LANOT_OK;
lanot_err_t lanot_net_open_setup(void) {
  ++setups;
  return setup_result;
}

struct TestPlatform : Platform {
  std::string logged;
  const SystemInfo& info() override {
    static const SystemInfo system = {"", "", "", "", "", "", ""};
    return system;
  }
  uint64_t uptime_seconds() override { return 0; }
  bool free_space(uint64_t*, uint64_t*) override { return false; }
  void request_reset() override {}
  void request_stop() override {}
  void log(lanot_log_level_t, const char* message) override { logged += message; }
};

static void test_commands() {
  static TestPlatform platform;
  core_init(&platform, nullptr);
  CHECK(lanot_net_register() == LANOT_OK);
  const std::string text = "[Network net]\nprefix = w\n";
  static DeviceConfig config;
  static BoardProfile board;
  CHECK(config.parse(text.data(), text.size(), nullptr) == LANOT_OK);
  static Node root("Test");
  static ModuleManager modules(root);
  CHECK(modules.load(config, board) == LANOT_OK);
  static Dispatcher dispatcher(root, platform);

  const std::string secret = "p:a=s&s MARK";
  const auto send = [&](const std::string& command, const std::string& arguments = "") {
    char buffer[256];
    BufferSink sink(buffer, sizeof buffer);
    Reply reply(sink, ReplyFormat::kText);
    Args args;
    CHECK(args.parse(arguments.data(), arguments.size()));
    dispatcher.handle(command.data(), command.size(), args, reply);
    const std::string answer = sink.data();
    CHECK(answer.find("MARK") == std::string::npos);
    return answer.substr(0, answer.find("\r\n"));
  };

  CHECK(send("cap") == "wc we wf wi wm wr wo ws");
  fake_status = {};
  fake_status.mode = LANOT_NET_CONNECTED;
  snprintf(fake_status.ssid, sizeof fake_status.ssid, "home");
  snprintf(fake_status.ip, sizeof fake_status.ip, "192.0.2.7");
  CHECK(send("wm") == "connected" && send("we") == "none");
  CHECK(send("ws") == "home" && send("wi") == "192.0.2.7");
  CHECK(send("wr") == "None");
  fake_status.rssi = -61;
  CHECK(send("wr") == "-61");

  // Connected: nothing can be changed.
  CHECK(send("wo") == "False");
  CHECK(send("connect other:" + secret) == "Only available in setup mode");
  CHECK(send("wc", "ssid=other&password=12345678MARK") == "Only available in setup mode");
  CHECK(send("wf") == "Only available in setup mode");
  CHECK(set_ssid.empty() && forgotten == 0);

  fake_status.setup_open = true;
  CHECK(send("wo") == "True" && send("wm") == "connected");
  CHECK(send("connect other") == "Missing : between ssid and password");
  CHECK(send("connect other:short") == "Invalid ssid or password length");
  CHECK(send("connect " + std::string(33, 's') + ":" + secret) == "Invalid ssid or password length");
  CHECK(set_ssid.empty());
  CHECK(send("connect other:" + secret) == "Connecting to other");
  CHECK(set_ssid == "other" && set_password == secret);
  // The longest possible command has to fit in the dispatcher.
  const std::string longest(32, 's');
  CHECK(send("connect " + longest + ":" + std::string(64, 'a')) == "Connecting to " + longest);
  CHECK(set_password.size() == 64);
  CHECK(send("wc", "ssid=third&password=12345678MARK") == "Connecting to third");
  CHECK(set_ssid == "third" && set_password == "12345678MARK");
  CHECK(send("wc") == "Missing ssid");
  CHECK(send("wc", "ssid=open") == "Connecting to open" && set_password.empty());
  CHECK(send("wf") == "ok" && forgotten == 1);
  CHECK(send("connected") == "");
  CHECK(platform.logged.find("MARK") == std::string::npos);
}

// The commands of a console on the device: the setup network does not matter.
static void test_local_commands() {
  fake_status = {};
  fake_status.mode = LANOT_NET_CONNECTED;
  set_ssid.clear();
  forgotten = 0;

  bool known = false;
  const auto run = [&](const std::string& line) {
    char buffer[256];
    BufferSink sink(buffer, sizeof buffer);
    Reply reply(sink, ReplyFormat::kText);
    known = lanot_net_local_command(line.c_str(), &reply);
    const std::string answer = sink.data();
    CHECK(answer.find("MARK") == std::string::npos);
    return answer.substr(0, answer.find("\r\n"));
  };

  CHECK(run("connect other:pass:word MARK") == "Connecting to other" && known);
  CHECK(set_ssid == "other" && set_password == "pass:word MARK");
  CHECK(run("connect two words:") == "Connecting to two words" && set_password.empty());
  CHECK(run("connect other") == "Missing : between ssid and password" && known);
  CHECK(run("connect other:MARK") == "Invalid ssid or password length" && known);
  CHECK(run("connect " + std::string(33, 's') + ":12345678") == "Invalid ssid or password length");
  CHECK(run("forget") == "ok" && known && forgotten == 1);
  CHECK(run("setup") == "ok" && known && setups == 1);
  setup_result = LANOT_ERR_NO_MEM;
  CHECK(run("setup") == "Busy, try again" && known);
  for (const char* line : {"", "connect", "connected", "forget it", "setups", "wf", "wc ssid=x"}) {
    CHECK(run(line).empty() && !known);
  }
  CHECK(forgotten == 1);
}

static void test_hidden_input() {
  // What a console would show of a line: the check runs before each character is added.
  const auto shown = [](const std::string& line) {
    std::string text;
    for (size_t i = 0; i < line.size(); ++i) text += lanot_net_hides_input(line.data(), i) ? '*' : line[i];
    return text;
  };
  CHECK(shown("connect home:a:b c") == "connect home:*****");
  CHECK(shown("wc ssid=home&password=abc") == "wc ssid=home&password=***");
  CHECK(shown("wc password=abc") == "wc password=***");
  CHECK(shown("bv value=true") == "bv value=true");
  CHECK(shown("connect") == "connect");
  CHECK(shown("a:b") == "a:b");
}

int main() {
  test_first_boot();
  test_window_closes();
  test_wrong_credentials_in_setup();
  test_boot_with_credentials();
  test_fallback();
  test_fallback_recovers();
  test_lost_connection();
  test_timeout_and_broken_radio();
  test_change_while_connected();
  test_forget_and_button();
  test_text();
  test_commands();
  test_local_commands();
  test_hidden_input();
  printf("%d checks, %d failed\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
