// The state machine against a fake radio, and the commands against a fake lanot_net.h.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "lanot/lanot_net.h"
#include "net_link.hpp"
#include "net_machine.hpp"
#include "net_scan.hpp"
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
  bool can_scan = true;
  int disconnects = 0;
  int scans = 0;
  int stopped_scans = 0;
  int ended_scans = 0;  // counted by the test
  std::vector<std::string> attempts;
  std::string stored;
  std::vector<lanot_net_event_t> events;

  void set_radio(bool want_station, bool want_setup) override {
    station = want_station;
    setup = want_setup;
  }
  bool connect(const Credentials& credentials) override {
    CHECK(station && scans == ended_scans + stopped_scans);  // never both
    attempts.push_back(credentials.ssid);
    return can_connect;
  }
  void disconnect() override { ++disconnects; }
  bool start_scan() override {
    CHECK(station && setup);
    ++scans;
    return can_scan;
  }
  void stop_scan() override {
    CHECK(station && setup);
    ++stopped_scans;
  }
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
  explicit Fixture(int64_t window = 300000, bool station_only = false) : machine(radio, window, station_only) {}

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

static void test_station_only() {
  Fixture f(300000, true);
  f.start(nullptr);
  CHECK(!f.radio.setup && !f.radio.station && f.radio.events.empty());
  CHECK(f.machine.mode() == LANOT_NET_OFF && f.machine.next() == Machine::kNever);

  Fixture g(300000, true);
  g.start("home");
  g.run_failing(600000);
  CHECK(g.radio.attempts.size() > Machine::kFallbackAttempts && !g.radio.setup && g.radio.events.empty());
  g.advance();
  g.machine.on_connected(g.now);
  CHECK(g.machine.mode() == LANOT_NET_CONNECTED && g.last_event(LANOT_NET_EVENT_UP));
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
  CHECK(f.radio.attempts.size() > 110 && f.radio.attempts.size() < 135);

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

// --- Scan ---

static void test_scan() {
  Fixture f;
  f.start(nullptr);
  CHECK(f.machine.can_scan() && !f.radio.station);
  const int64_t closes = f.machine.next();
  f.machine.scan(f.now);
  CHECK(f.radio.scans == 1 && f.radio.station && f.radio.setup);
  CHECK(f.machine.scanning() && !f.machine.can_scan());
  CHECK(f.machine.mode() == LANOT_NET_SETUP && f.machine.setup_open());
  f.machine.scan(f.now);
  CHECK(f.radio.scans == 1);
  ++f.radio.ended_scans;
  f.machine.on_scan_done();
  CHECK(!f.machine.scanning() && f.machine.can_scan());
  CHECK(f.radio.setup && !f.radio.station && f.radio.stopped_scans == 0);
  CHECK(f.machine.next() == closes);  // scanning does not keep the setup network open
  f.machine.on_scan_done();           // from a scan that was stopped
  CHECK(!f.radio.station);

  // The event never comes
  f.machine.scan(f.now);
  f.advance();
  CHECK(!f.machine.scanning() && f.radio.stopped_scans == 1 && !f.radio.station && f.radio.setup);

  // It cannot be started
  f.radio.can_scan = false;
  f.machine.scan(f.now);
  ++f.radio.ended_scans;
  CHECK(f.radio.scans == 3 && !f.machine.scanning() && !f.radio.station);
}

static void test_scan_and_connect() {
  Fixture f;
  f.start(nullptr);
  f.machine.scan(f.now);
  f.machine.set_credentials(credentials_for("home"), f.now);
  CHECK(f.radio.stopped_scans == 1 && !f.machine.scanning() && f.radio.attempts.empty());
  f.machine.scan(f.now);  // not between the attempts of new credentials either
  f.advance();
  CHECK(f.radio.attempts.size() == 1);
  f.machine.on_scan_done();  // the event of the scan that was stopped
  f.machine.scan(f.now);
  CHECK(f.radio.scans == 1 && f.radio.station && f.machine.mode() == LANOT_NET_CONNECTING);
  f.machine.on_disconnected(LANOT_NET_ERROR_AUTH, f.now);
  f.machine.scan(f.now);
  CHECK(f.radio.scans == 1);
  f.run_failing(10000, LANOT_NET_ERROR_AUTH);
  CHECK(f.radio.attempts.size() == Machine::kTrialAttempts && f.machine.can_scan());  // given up

  f.machine.set_credentials(credentials_for("home"), f.now);
  f.advance();
  f.machine.on_connected(f.now);
  CHECK(f.radio.setup && !f.machine.can_scan());  // closing
  f.advance();
  CHECK(!f.radio.setup && !f.machine.can_scan());
}

static void test_scan_and_the_rest() {
  // The setup network of a device whose stored network is away: the next attempt waits for the scan
  Fixture f;
  f.start("home");
  f.run_failing(16000);
  CHECK(f.radio.setup && f.machine.can_scan());
  const size_t attempts = f.radio.attempts.size();
  f.advance();
  CHECK(f.radio.attempts.size() == attempts + 1 && !f.machine.can_scan());  // an attempt under way is left alone
  f.machine.scan(f.now);
  CHECK(f.radio.scans == 0);
  f.machine.on_disconnected(LANOT_NET_ERROR_NOT_FOUND, f.now);
  f.now = f.machine.next() - 500;
  f.machine.scan(f.now);
  CHECK(f.radio.scans == 1);
  f.advance();
  f.advance();
  CHECK(f.machine.scanning() && f.radio.attempts.size() == attempts + 1);
  ++f.radio.ended_scans;
  f.machine.on_scan_done();
  CHECK(f.radio.station);  // it still has a network to join
  f.advance();
  CHECK(f.radio.attempts.size() == attempts + 2);

  // Connected, with the setup network opened by hand
  Fixture g;
  g.start("home");
  g.machine.on_connected(g.now);
  g.machine.scan(g.now);
  CHECK(g.radio.scans == 0);
  g.machine.open_setup(g.now);
  g.machine.scan(g.now);
  CHECK(g.radio.scans == 1 && g.machine.mode() == LANOT_NET_CONNECTED);
  ++g.radio.ended_scans;
  g.machine.on_scan_done();
  CHECK(g.radio.station && g.machine.mode() == LANOT_NET_CONNECTED);
  g.machine.scan(g.now);
  g.machine.forget(g.now);
  CHECK(g.radio.stopped_scans == 1 && !g.radio.station && g.radio.setup);

  // The window closes meanwhile
  g.now = g.machine.next() - 500;
  g.machine.scan(g.now);
  g.advance();
  CHECK(!g.radio.setup && !g.radio.station && g.radio.stopped_scans == 2 && g.machine.mode() == LANOT_NET_OFF);
}

static std::string names(const NetworkList& list) {
  std::string all;
  for (size_t i = 0; i < list.size(); ++i) all += std::string(i > 0 ? "|" : "") + list.name(i);
  return all;
}

static void test_network_list() {
  NetworkList list;
  CHECK(list.size() == 0);
  for (const char* name : {"", "a\tb", "a\rb", "a\nb", "\x7f", "a\xc2\x85", "\xff\xfe", "caf\xe9", "cut\xc3"}) list.add(name, -1);
  list.add(std::string(33, 'x').c_str(), -1);
  CHECK(list.size() == 0);
  list.add("weak", -90);
  list.add("strong", -40);
  list.add("middle", -60);
  CHECK(names(list) == "strong|middle|weak");
  list.add("weak", -50);  // another access point of the same network
  list.add("strong", -70);
  CHECK(names(list) == "strong|weak|middle");
  list.add(" a&b=\"c\\\xc3\xa5 ", -200);
  CHECK(names(list) == "strong|weak|middle| a&b=\"c\\\xc3\xa5 ");

  list.clear();
  for (int i = 0; i < 60; ++i) list.add(("n" + std::to_string(i)).c_str(), -90 + i);
  CHECK(list.size() == NetworkList::kCapacity);
  CHECK(std::string(list.name(0)) == "n59" && std::string(list.name(19)) == "n40");
  list.add("late", -90);
  list.add("n40", -10);
  CHECK(list.size() == 20 && std::string(list.name(0)) == "n40" && std::string(list.name(19)) == "n41");
  const std::string longest(32, 'x');
  list.add(longest.c_str(), 5);
  CHECK(list.size() == 20 && longest == list.name(0));
}

static void test_scan_result() {
  Scan scan;
  CHECK(scan.request() == LANOT_ERR_INVALID_STATE && !scan.pending() && scan.result() == nullptr);
  scan.update(false, true, true);
  CHECK(scan.result() == nullptr);  // there was none
  CHECK(scan.request() == LANOT_OK && scan.pending());
  scan.update(false, true, true);  // something else happened before the request arrived
  CHECK(scan.pending());
  scan.taken();
  scan.update(true, false, true);
  scan.add("one", -50);
  CHECK(scan.pending() && scan.result() == nullptr);
  scan.update(false, true, true);
  CHECK(scan.result() != nullptr && names(*scan.result()) == "one");

  CHECK(scan.request() == LANOT_OK && scan.result() == nullptr);  // from here on the old one is gone
  scan.withdraw();
  CHECK(!scan.pending() && scan.result() != nullptr && scan.result()->size() == 0);

  CHECK(scan.request() == LANOT_OK);
  scan.update(false, false, false);  // the setup network closes before the request arrives
  scan.add("late", -50);
  scan.taken();
  scan.update(false, false, false);
  CHECK(scan.result() == nullptr && scan.request() == LANOT_ERR_INVALID_STATE);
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
    make_hostname(nullptr, name.c_str(), hostname);
    return std::string(hostname);
  };
  CHECK(host("NodeTest") == "nodetest");
  CHECK(host("--Living  room_1!") == "living-room-1");
  CHECK(host("") == "lanot" && host("\xe5\xae\xa2\xe5\x8e\x85") == "lanot");
  CHECK(host(std::string(80, 'a')) == std::string(32, 'a'));
  CHECK(host(std::string(31, 'a') + "-b") == std::string(31, 'a'));

  // The name that the owner gave, and the one from the configuration when nothing is left of it
  const auto own = [&](const char* name) {
    make_hostname(name, "nodetest", hostname);
    return std::string(hostname);
  };
  CHECK(own(nullptr) == "nodetest" && own("") == "nodetest");
  CHECK(own("Stue") == "stue" && own("Stue, vinduet") == "stue-vinduet");
  CHECK(own(u8"Bl\u00e5b\u00e6r p\u00e5 kj\u00f8kkenet") == "blabaer-pa-kjokkenet");
  CHECK(own(u8"\u00c6\u00d8\u00c5 \u00d6\u00dc\u00c9\u00ff") == "aeoa-ouey");
  CHECK(own(u8"Sma\u030a rom") == "sma-rom");  // the mark on its own, as macOS may write it
  CHECK(own(u8"\u00d7 \u00f7 \u00de") == "nodetest" && own(u8"\u5ba2\u5385") == "nodetest" && own("...") == "nodetest");
  CHECK(own(u8"\u5ba2\u5385 2") == "2");
  for (size_t length = 28; length <= 34; ++length) {
    // Never half of the two letters, and never too long
    const std::string made = own((std::string(length, 'a') + u8"\u00e6").c_str());
    CHECK(made == std::string(std::min<size_t>(length, 32), 'a') + (length <= 30 ? "ae" : ""));
  }
  CHECK(own("\xc3") == "nodetest" && own("a\xcc") == "a");  // cut off: does not read past the end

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

// --- How steady the connection is ---

static void test_link_history() {
  Fixture f;
  const LinkHistory& link = f.machine.link();
  f.start("home");
  CHECK(!link.connected && link.disconnects == 0);
  // Attempts that fail do not count, and neither does their reason
  f.machine.on_disconnected(LANOT_NET_ERROR_NOT_FOUND, f.now, 201);
  CHECK(link.disconnects == 0 && link.reason == 0);
  f.advance();
  f.now += 500;
  f.machine.on_connected(f.now);
  CHECK(link.connected && link.connected_at == f.now && link.disconnects == 0);

  // The access point goes away and takes four attempts to come back
  f.now += 60000;
  const int64_t lost = f.now;
  f.machine.on_disconnected(LANOT_NET_ERROR_OTHER, f.now, 200);
  CHECK(!link.connected && link.disconnects == 1 && link.reason == 200 && link.lost_at == lost);
  for (const uint8_t reason : {201, 201, 4, 15}) {
    f.advance();
    f.machine.on_disconnected(LANOT_NET_ERROR_NOT_FOUND, f.now, reason);
  }
  CHECK(link.disconnects == 1 && link.reason == 200 && link.lost_at == lost);
  f.advance();
  f.machine.on_connected(f.now);
  CHECK(link.connected && link.connected_at == f.now && link.disconnects == 1 && link.reason == 200);
  // An address that is renewed is no new connection
  const int64_t connected = f.now;
  f.machine.on_connected(f.now + 5000);
  CHECK(link.connected_at == connected);

  // The address, not the radio. The event of the driver that follows is not a second one
  f.now += 1000;
  f.machine.on_address_lost(f.now);
  CHECK(!link.connected && link.disconnects == 2 && link.reason == 0 && link.lost_at == f.now);
  f.machine.on_disconnected(LANOT_NET_ERROR_OTHER, f.now, 8);
  CHECK(link.disconnects == 2 && link.reason == 0);

  // Ended by a command
  f.advance();
  f.machine.on_connected(f.now);
  f.machine.set_credentials(credentials_for("other"), f.now);
  f.machine.on_disconnected(LANOT_NET_ERROR_OTHER, f.now, 8);
  CHECK(!link.connected && link.disconnects == 2);
  f.advance();
  f.machine.on_connected(f.now);
  CHECK(link.connected);
  f.machine.forget(f.now);
  CHECK(!link.connected && link.disconnects == 2);
}

// The pauses between attempts, which start over after every connection.
static void test_back_off(bool station_only) {
  Fixture f(300000, station_only);
  f.start("home");
  f.machine.on_connected(f.now);
  const std::vector<int> mains = {1, 2, 4, 8, 16, 30, 30};
  const std::vector<int> battery = {1, 2, 4, 8, 16, 32, 60, 60};
  for (int round = 0; round < 2; ++round) {
    f.machine.on_disconnected(LANOT_NET_ERROR_OTHER, f.now, 200);
    CHECK(f.machine.next() - f.now == 1000);
    for (const int seconds : station_only ? battery : mains) {
      f.advance();
      f.machine.on_disconnected(LANOT_NET_ERROR_NOT_FOUND, f.now, 201);
      CHECK(f.machine.next() - f.now == seconds * 1000);
    }
    f.advance();
    f.machine.on_connected(f.now);
  }
}

// Slower while the setup network is open, because an attempt disturbs it
static void test_setup_retry() {
  Fixture f;
  f.start("home");
  f.run_failing(16000);
  CHECK(f.radio.setup);
  for (int i = 0; i < 2; ++i) {
    f.now = f.machine.next();
    f.machine.tick(f.now);
    f.machine.on_disconnected(LANOT_NET_ERROR_NOT_FOUND, f.now, 201);
    CHECK(f.machine.next() - f.now == 60000);
  }
}

static void test_signal() {
  Fixture f;
  const LinkHistory& link = f.machine.link();
  f.machine.on_signal(-50);  // not started
  f.start("home");
  f.machine.on_signal(-50);  // not connected
  CHECK(link.rssi == 0 && link.lowest_rssi == 0);
  f.machine.on_connected(f.now);
  for (const int rssi : {-61, -78, -70, 0, 3, -200}) f.machine.on_signal(rssi);  // the last three make no sense
  CHECK(link.rssi == -70 && link.lowest_rssi == -78 && link.lost_rssi == 0);
  f.machine.on_disconnected(LANOT_NET_ERROR_OTHER, f.now, 200);
  CHECK(link.lost_rssi == -70 && link.lowest_rssi == -78);
  f.machine.on_signal(-90);
  CHECK(link.lost_rssi == -70 && link.lowest_rssi == -78);

  f.advance();
  f.machine.on_connected(f.now);
  f.machine.on_signal(-60);
  CHECK(link.lost_rssi == -70 && link.lowest_rssi == -78);
  lanot_net_link_t described = describe_link(link, f.now, Sdk::kIdf);
  CHECK(described.lowest_rssi == -78 && described.last_rssi == -70);
  // Lost again before anything was measured: not the number of an older connection
  f.machine.on_disconnected(LANOT_NET_ERROR_OTHER, f.now, 200);
  f.advance();
  f.machine.on_connected(f.now);
  f.machine.on_disconnected(LANOT_NET_ERROR_OTHER, f.now, 200);
  described = describe_link(link, f.now, Sdk::kIdf);
  CHECK(described.lowest_rssi == -78 && described.last_rssi == 0);
}

static void test_describe_link() {
  LinkHistory history;
  lanot_net_link_t link = describe_link(history, 5000, Sdk::kIdf);
  CHECK(!link.connected && link.connected_s == 0 && link.disconnects == 0 && link.reason_name == nullptr);

  history.connected = true;
  history.connected_at = 10000;
  link = describe_link(history, 71999, Sdk::kIdf);
  CHECK(link.connected && link.connected_s == 61 && link.last_disconnect_s == 0);

  history.disconnects = 3;
  history.reason = 200;
  history.lost_at = 2000;
  // longer than 32 bits of milliseconds
  link = describe_link(history, 2000 + 5000000000, Sdk::kEsp8266);
  CHECK(link.disconnects == 3 && link.last_disconnect_s == 5000000 && link.reason == 200);
  CHECK(std::string(link.reason_name) == "beacon timeout");
  link = describe_link(history, 1000, Sdk::kIdf);  // never below zero
  CHECK(link.last_disconnect_s == 0 && link.connected_s == 0);
  history.connected = false;
  CHECK(describe_link(history, 71999, Sdk::kIdf).connected_s == 0);
}

static void test_reason_names() {
  const auto name = [](int reason, Sdk sdk) { return std::string(reason_name(static_cast<uint8_t>(reason), sdk)); };
  for (const Sdk sdk : {Sdk::kIdf, Sdk::kEsp8266}) {
    CHECK(name(0, sdk) == "address lost" && name(4, sdk) == "inactivity" && name(8, sdk) == "disassociated, leaving");
    CHECK(name(15, sdk) == "4-way handshake timeout" && name(200, sdk) == "beacon timeout");
    CHECK(name(201, sdk) == "no AP found" && name(202, sdk) == "auth fail");
    CHECK(name(99, sdk) == "other" && name(255, sdk) == "other");
  }
  // The SDKs go different ways here
  CHECK(name(207, Sdk::kIdf) == "roaming" && name(207, Sdk::kEsp8266) == "basic rate not supported");
  CHECK(name(212, Sdk::kIdf) == "no AP with enough signal" && name(212, Sdk::kEsp8266) == "other");
}

// --- Commands ---

static lanot_net_status_t fake_status;
static lanot_net_link_t fake_link;
static std::string set_ssid;
static std::string set_password;
static int forgotten = 0;

lanot_err_t lanot_net_get_status(lanot_net_status_t* status) {
  *status = fake_status;
  return LANOT_OK;
}
lanot_err_t lanot_net_get_link(lanot_net_link_t* link) {
  *link = fake_link;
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

static int scans = 0;
static lanot_err_t scan_result = LANOT_OK;
static bool scan_pending = true;
static std::vector<std::string> fake_networks;
lanot_err_t lanot_net_scan(void) {
  ++scans;
  return scan_result;
}
lanot_err_t lanot_net_network(size_t index, char (*name)[LANOT_NET_SSID_SIZE]) {
  if (scan_pending) return LANOT_ERR_INVALID_STATE;
  if (index >= fake_networks.size()) return LANOT_ERR_NOT_FOUND;
  snprintf(*name, sizeof *name, "%s", fake_networks[index].c_str());
  return LANOT_OK;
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
  Origin origin = Origin::kSetup;
  const auto send = [&](const std::string& command, const std::string& arguments = "") {
    char buffer[256];
    BufferSink sink(buffer, sizeof buffer);
    Reply reply(sink, ReplyFormat::kText);
    Args args;
    CHECK(args.parse(arguments.data(), arguments.size()));
    dispatcher.handle(command.data(), command.size(), args, reply, origin);
    const std::string answer = sink.data();
    CHECK(answer.find("MARK") == std::string::npos);
    return answer.substr(0, answer.find("\r\n"));
  };

  CHECK(send("cap") == "wc wt wy wx wd we wf wi wl wb wm wn wr wa wo ws");
  fake_status = {};
  fake_status.mode = LANOT_NET_CONNECTED;
  snprintf(fake_status.ssid, sizeof fake_status.ssid, "home");
  snprintf(fake_status.ip, sizeof fake_status.ip, "192.0.2.7");
  CHECK(send("wm") == "connected" && send("we") == "none");
  CHECK(send("ws") == "home" && send("wi") == "192.0.2.7");
  CHECK(send("wr") == "None");
  fake_status.rssi = -61;
  CHECK(send("wr") == "-61");

  fake_link = {};
  CHECK(send("wt") == "None" && send("wd") == "0" && send("wl") == "None" && send("wy") == "None");
  CHECK(send("wb") == "None" && send("wx") == "None");
  fake_link = {true, 812, 2, 874, -78, -76, 200, "beacon timeout"};
  CHECK(send("wb") == "-78" && send("wx") == "-76");
  CHECK(send("wt") == "812" && send("wd") == "2" && send("wl") == "874" && send("wy") == "200 beacon timeout");

  // Connected: nothing can be changed.
  CHECK(send("wo") == "False");
  CHECK(send("connect other:" + secret) == "Only available in setup mode");
  CHECK(send("wc", "ssid=other&password=12345678MARK") == "Only available in setup mode");
  CHECK(send("wf") == "Only available in setup mode");
  CHECK(send("wa") == "Only available in setup mode" && send("wn") == "Only available in setup mode");
  CHECK(set_ssid.empty() && forgotten == 0 && scans == 0);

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

  // The setup network is open, but this comes from the other one
  origin = Origin::kNetwork;
  for (const std::string& command : {"connect other:" + secret, std::string("wc"), std::string("wf"), std::string("wa")}) {
    CHECK(send(command, "ssid=other&password=12345678MARK").compare(0, 8, "Refused:") == 0);
  }
  CHECK(set_password.empty() && forgotten == 1 && scans == 0);
  CHECK(send("wm") == "connected" && send("wo") == "True");
  origin = Origin::kSetup;

  CHECK(send("wa") == "ok" && scans == 1);
  scan_result = LANOT_ERR_INVALID_STATE;
  CHECK(send("wa") == "Busy, try again");
  CHECK(send("wn") == "None");
  scan_pending = false;
  CHECK(send("wn") == "");
  fake_networks = {"Home", " a&b=\"c\\ ", "bl\xc3\xa5"};
  CHECK(send("wn") == "Home\t a&b=\"c\\ \tbl\xc3\xa5");
  const auto json = [&] {
    char buffer[2048];
    BufferSink sink(buffer, sizeof buffer);
    Reply reply(sink, ReplyFormat::kJson);
    dispatcher.handle("wn", 2, Args(), reply);
    CHECK(!sink.overflowed());
    return std::string(buffer, sink.length());
  };
  CHECK(json() == R"({"value": "Home\t a&b=\"c\\ \tbl\u00e5"})");
  // Whatever is in range, it fits in the answers of the ESP8266: 1088 bytes, with a head of 224 and a callback of 64.
  std::string two_bytes;
  for (int i = 0; i < 16; ++i) two_bytes += "\xc3\xa5";
  for (const std::string& name : {two_bytes, std::string(32, '"'), std::string(32, 'x')}) {
    fake_networks.assign(NetworkList::kCapacity, name);
    const std::string answer = json();
    CHECK(answer.size() > 600 && answer.size() <= 1088 - 224 - 64 - 4);
    CHECK(answer.compare(answer.size() - 2, 2, "\"}") == 0);
  }
  fake_networks.assign(NetworkList::kCapacity, "Twenty names of 24 bytes");
  CHECK(json().size() == 20 * 24 + 19 * 2 + 13);  // all of them
  CHECK(platform.logged.find("MARK") == std::string::npos);
}

static void test_stats_text() {
  const auto text = [] {
    char buffer[256];
    BufferSink sink(buffer, sizeof buffer);
    Reply reply(sink, ReplyFormat::kText);
    reply.begin_string();
    lanot_net_write_link(&reply);
    reply.end_string();
    const std::string answer(buffer, sink.length());
    return answer.substr(0, answer.find("\r\n"));
  };
  fake_link = {};
  CHECK(text() == "; WiFi: not connected, 0 disconnects");
  fake_link = {true, 812, 1, 874, -78, -76, 200, "beacon timeout"};
  CHECK(text() == "; WiFi: connected for 812 s, lowest signal -78 dBm, 1 disconnect, the last 874 s ago at -76 dBm: 200 beacon timeout");
  fake_link = {true, 5, 0, 0, -128, 0, 0, nullptr};
  CHECK(text() == "; WiFi: connected for 5 s, lowest signal -128 dBm, 0 disconnects");
  fake_link = {false, 0, 4294967295u, 4294967295u, 0, 0, 0, "address lost"};
  CHECK(text() == "; WiFi: not connected, 4294967295 disconnects, the last 4294967295 s ago: 0 address lost");
}

static void test_power_save_option() {
  static TestPlatform platform;
  core_init(&platform, nullptr);  // the module is registered already
  const auto load = [](const std::string& option) {
    platform.logged.clear();
    const std::string text = "[Network net]\nprefix = w\n" + option;
    DeviceConfig config;
    BoardProfile board;
    CHECK(config.parse(text.data(), text.size(), nullptr) == LANOT_OK);
    Node root("Test");
    ModuleManager modules(root);
    CHECK(modules.load(config, board) == LANOT_OK);
    CHECK(root.first_child() != nullptr);  // also after a mistake
    return lanot_net_configured_power_save();
  };
  CHECK(load("power_save = max\n") == LANOT_NET_POWER_SAVE_MAX && platform.logged.empty());
  CHECK(load("") == LANOT_NET_POWER_SAVE_OFF && platform.logged.empty());
  CHECK(load("power_save = min\n") == LANOT_NET_POWER_SAVE_MIN && platform.logged.empty());
  CHECK(load("power_save = off\n") == LANOT_NET_POWER_SAVE_OFF && platform.logged.empty());
  for (const char* wrong : {"none", "true", "MAX", "minimum", "0"}) {
    CHECK(load("power_save = min\n") == LANOT_NET_POWER_SAVE_MIN);
    CHECK(load(std::string("power_save = ") + wrong + "\n") == LANOT_NET_POWER_SAVE_OFF);
    CHECK(platform.logged.find("power_save") != std::string::npos);
  }
}

static uint32_t ip(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
  const uint8_t bytes[4] = {a, b, c, d};
  uint32_t address = 0;
  memcpy(&address, bytes, sizeof address);
  return address;
}

static void test_setup_client() {
  const uint32_t own = ip(192, 168, 4, 1);
  const uint32_t phone = ip(192, 168, 4, 2);
  fake_status = {};
  fake_status.mode = LANOT_NET_SETUP;
  snprintf(fake_status.ip, sizeof fake_status.ip, "192.168.4.1");
  CHECK(!lanot_net_is_setup_client(phone, own));
  fake_status.setup_open = true;
  CHECK(lanot_net_is_setup_client(phone, own));
  CHECK(!lanot_net_is_setup_client(own, own));
  CHECK(!lanot_net_is_setup_client(ip(192, 168, 5, 2), own));
  CHECK(!lanot_net_is_setup_client(phone, ip(192, 0, 2, 7)));
  CHECK(!lanot_net_is_setup_client(0, 0));
  // opened by hand on a device that is on a network
  fake_status.mode = LANOT_NET_CONNECTED;
  snprintf(fake_status.ip, sizeof fake_status.ip, "192.0.2.7");
  CHECK(lanot_net_is_setup_client(phone, own));
  CHECK(!lanot_net_is_setup_client(ip(192, 0, 2, 9), own));
  CHECK(!lanot_net_is_setup_client(ip(192, 0, 2, 9), ip(192, 0, 2, 7)));
  // which has the same addresses as the setup network
  snprintf(fake_status.ip, sizeof fake_status.ip, "192.168.4.77");
  CHECK(!lanot_net_is_setup_client(phone, own));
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
  test_station_only();
  test_window_closes();
  test_wrong_credentials_in_setup();
  test_boot_with_credentials();
  test_fallback();
  test_fallback_recovers();
  test_lost_connection();
  test_timeout_and_broken_radio();
  test_change_while_connected();
  test_forget_and_button();
  test_scan();
  test_scan_and_connect();
  test_scan_and_the_rest();
  test_network_list();
  test_scan_result();
  test_text();
  test_link_history();
  test_back_off(false);
  test_back_off(true);
  test_setup_retry();
  test_signal();
  test_describe_link();
  test_reason_names();
  test_commands();
  test_stats_text();
  test_power_save_option();
  test_setup_client();
  test_local_commands();
  test_hidden_input();
  printf("%d checks, %d failed\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
