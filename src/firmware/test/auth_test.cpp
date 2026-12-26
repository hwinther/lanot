// Signed commands: SHA-256 and HMAC against published vectors, what is accepted and refused from where, and the counter when
// the power fails.
#include <cstring>
#include <string>

#include "check.hpp"
#include "fakes.hpp"
#include "prometheus/auth.hpp"
#include "prometheus/schema.hpp"

using namespace prometheus;

namespace {

constexpr char kDevice[] = "a0b1c2d3e4f5";

class ClockPlatform : public FakePlatform {
 public:
  uint64_t seconds = 0;
  uint64_t uptime_seconds() override { return seconds; }
};

ClockPlatform platform;
FakeHal hal;

std::string hex(const uint8_t* data, size_t length) {
  std::string out;
  char digits[3];
  for (size_t i = 0; i < length; ++i) {
    snprintf(digits, sizeof digits, "%02x", data[i]);
    out += digits;
  }
  return out;
}

std::string sha256(const std::string& text, size_t piece) {
  Sha256 hash;
  for (size_t i = 0; i < text.size(); i += piece) hash.update(text.data() + i, std::min(piece, text.size() - i));
  uint8_t digest[Sha256::kSize];
  hash.finish(digest);
  return hex(digest, sizeof digest);
}

void test_sha256() {
  // FIPS 180-2, appendix B, and the empty message
  for (const size_t piece : {size_t{1}, size_t{7}, size_t{64}, size_t{1000}}) {
    CHECK_STR(sha256("", piece), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK_STR(sha256("abc", piece), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK_STR(sha256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", piece),
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  }
  CHECK_STR(sha256(std::string(1000000, 'a'), 4096), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

void test_hmac() {
  // RFC 4231, all seven. The fifth is truncated to 128 bits there.
  struct Vector {
    std::string key;
    std::string data;
    const char* mac;
  };
  std::string counting;
  for (char c = 1; c <= 25; ++c) counting += c;
  const Vector vectors[] = {
      {std::string(20, '\x0b'), "Hi There", "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"},
      {"Jefe", "what do ya want for nothing?", "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"},
      {std::string(20, '\xaa'), std::string(50, '\xdd'),
       "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe"},
      {counting, std::string(50, '\xcd'), "82558a389a443c0ea4cc819899f2083a85f0faa3e578f8077a2e3ff46729665b"},
      {std::string(20, '\x0c'), "Test With Truncation", "a3b6167473100ee06e0c796c2955552b"},
      {std::string(131, '\xaa'), "Test Using Larger Than Block-Size Key - Hash Key First",
       "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"},
      {std::string(131, '\xaa'),
       "This is a test using a larger than block-size key and a larger than block-size data. The key needs to be hashed "
       "before being used by the HMAC algorithm.",
       "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2"},
  };
  for (const Vector& vector : vectors) {
    HmacSha256 hash(reinterpret_cast<const uint8_t*>(vector.key.data()), vector.key.size());
    hash.update(vector.data.data(), vector.data.size());
    uint8_t mac[HmacSha256::kSize];
    hash.finish(mac);
    CHECK_STR(hex(mac, sizeof mac).substr(0, strlen(vector.mac)), vector.mac);
  }
  const uint8_t a[] = {1, 2, 3};
  const uint8_t b[] = {1, 2, 4};
  CHECK(equal_constant_time(a, a, 3) && !equal_constant_time(a, b, 3) && equal_constant_time(a, b, 2));
}

int g_runs = 0;
lanot_err_t run(lanot_node_t*, const lanot_args_t* args, lanot_reply_t* reply) {
  ++g_runs;
  const char* x = lanot_args_str(args, "x");
  lanot_reply_str(reply, x != nullptr ? x : "ran");
  return LANOT_OK;
}
bool custom(void*, const char* command, const lanot_args_t*, lanot_reply_t* reply) {
  ++g_runs;
  lanot_reply_str(reply, command);
  return true;
}

const lanot_arg_t kArgs[] = {{"x", LANOT_TYPE_STRING, false, nullptr}, LANOT_ARG_END};
const lanot_command_t kCommands[] = {
    {"open", "o", true, LANOT_OPEN, run, LANOT_READ, LANOT_TYPE_STRING, nullptr, kArgs},
    {"signed", "s", true, LANOT_SIGNED, run, LANOT_ACTION, LANOT_TYPE_STRING, nullptr, kArgs},
    {"args", "a", true, LANOT_SIGNED_ARGS, run, LANOT_WRITE, LANOT_TYPE_STRING, nullptr, kArgs},
    {"setup", "p", true, LANOT_SIGNED_OR_SETUP, run, LANOT_ACTION, LANOT_TYPE_STRING, nullptr, kArgs},
    {"quiet", "q", false, LANOT_SIGNED, run, LANOT_ACTION, LANOT_TYPE_NONE, nullptr, nullptr},
    LANOT_COMMAND_END};

struct Device {
  explicit Device(FakeAuthStore& store, bool allow_unsigned = false) : root("Test", kCommands), dispatcher(root, platform) {
    dispatcher.auth().begin(store, kDevice, allow_unsigned);
  }

  std::string send(const std::string& datagram, Origin origin = Origin::kNetwork) {
    FrameParser parser;
    const std::string answer = send_datagram(dispatcher, parser, datagram, origin);
    return answer.substr(0, answer.find("\r\n"));
  }
  std::string http(const std::string& target, Origin origin = Origin::kNetwork) {
    JsonApi api(dispatcher);
    StringSink sink;
    const HttpStatus status = api.handle(target.data(), target.size(), sink, origin);
    return std::to_string(static_cast<int>(status)) + " " + sink.text;
  }

  Node root;
  Dispatcher dispatcher;
};

const uint8_t* test_key() {
  static uint8_t key[kDeviceKeySize];
  for (size_t i = 0; i < sizeof key; ++i) key[i] = static_cast<uint8_t>(i);
  return key;
}

std::string mac_of(const std::string& command, const std::string& arguments, const char* device = kDevice,
                   uint8_t change_key = 0) {
  uint8_t key[kDeviceKeySize];
  memcpy(key, test_key(), sizeof key);
  key[31] ^= change_key;
  Args args;
  CHECK(args.parse(arguments.data(), arguments.size()));
  uint8_t mac[HmacSha256::kSize];
  sign_command(key, device, command.c_str(), args, mac);
  return hex(mac, sizeof mac);
}

// The arguments with `_n` and `_mac`
std::string sign(const std::string& command, uint64_t number, const std::string& arguments = "") {
  const std::string all = arguments + (arguments.empty() ? "" : "&") + "_n=" + std::to_string(number);
  return all + "&_mac=" + mac_of(command, all);
}
std::string frame(const std::string& command, uint64_t number, const std::string& arguments = "") {
  return command + "\r" + sign(command, number, arguments) + "\n";
}

FakeAuthStore store_with_key() {
  FakeAuthStore store;
  store.record.has_key = true;
  memcpy(store.record.key, test_key(), kDeviceKeySize);
  return store;
}

// Computed with hmac and hashlib of Python. Every client has the same ones in its tests.
void test_format() {
  CHECK_STR(mac_of("reset", "_n=1"), "6288733fbbb9463ac1eb767958b9295643e7460cb6e1d390aed1f55e26c13b83");
  CHECK_STR(mac_of("os", "_n=2"), "45b09574ffd948eb6a291b348f5958c65f8eb6c9f279f81bf2c12715d8c5844e");
  CHECK_STR(mac_of("connect home:pass word", "_n=4"), "9c514746751b862bdbedcfde3de474db71c2c05e39b46be47531dbbb4fa5790b");
  CHECK_STR(mac_of("x", "b&a=&_n=5"), "38e08bac181a69b246441adbbb4171b045c70aba4f0b4cdf9821331e50972cac");
  CHECK_STR(mac_of("x", "_n=5&a=&b"), "38e08bac181a69b246441adbbb4171b045c70aba4f0b4cdf9821331e50972cac");  // in any order
  CHECK_STR(mac_of("x", "_n=5&a=&_mac=anything&b"), "38e08bac181a69b246441adbbb4171b045c70aba4f0b4cdf9821331e50972cac");
  // decoded, so the same for both transports
  const std::string encoded = "_n=3&password=p%C3%A4%3Dss&ssid=My%20net%20%26%20more";
  Args args;
  CHECK(args.parse(encoded.data(), encoded.size(), ArgsFormat::kUrl));
  uint8_t key[kDeviceKeySize];
  memcpy(key, test_key(), sizeof key);
  uint8_t mac[HmacSha256::kSize];
  sign_command(key, kDevice, "wc", args, mac);
  CHECK_STR(hex(mac, sizeof mac), "482928e665ca373b7e39009f45565133fc5d74b0a649d1206fcbf0b1bac4fcd5");
  // what belongs to which part is part of it
  CHECK(mac_of("x", "a=1&b=2") != mac_of("x", "a=12&b="));
  CHECK(mac_of("x", "ab=1") != mac_of("x", "a=b1"));
  CHECK(mac_of("x", "a") != mac_of("x", "a="));
  CHECK(mac_of("x", "a") != mac_of("x", "a=-"));
}

void test_signed() {
  FakeAuthStore store = store_with_key();
  Device device(store);
  platform.resets = platform.stops = 0;
  g_runs = 0;
  CHECK_STR(device.send("auth\r\n"), "lanot1 a0b1c2d3e4f5 0 key");
  CHECK_STR(device.http("auth"), "200 {\"value\": \"lanot1 a0b1c2d3e4f5 0 key\"}");

  // without a signature
  CHECK_STR(device.send("reset\r\n"), "Refused: needs a signature");
  CHECK_STR(device.send("die\r\n"), "Refused: needs a signature");
  CHECK_STR(device.send("s\r\n"), "Refused: needs a signature");
  CHECK_STR(device.send("s\r_n=1\n"), "Refused: needs a signature");
  CHECK_STR(device.send("s\r_mac=1\n"), "Refused: needs a signature");
  CHECK_STR(device.send("s\r_n&_mac\n"), "Refused: needs a signature");
  CHECK_STR(device.send("q\r\n"), "Refused: needs a signature");  // it says so although `q` never answers
  CHECK_STR(device.http("reset"), "403 {\"value\": \"Refused: needs a signature\"}");
  CHECK_STR(device.http("s?callback=f"), "403 f({\"value\": \"Refused: needs a signature\"})");
  // open ones work as before, whatever arguments they get
  CHECK_STR(device.send("o\r\n"), "ran");
  CHECK_STR(device.send("o\rx=1&_n=1&_mac=no\n"), "1");
  CHECK_STR(device.send("version\r\n"), "1.2.3/4.5.6");
  CHECK_STR(device.send("cap\r\n"), "a o q p s");
  CHECK_EQ(g_runs, 2);
  CHECK_EQ(platform.resets + platform.stops, 0);

  // once
  const std::string reset = frame("reset", 1);
  CHECK_STR(device.send(reset), "ok");
  CHECK_STR(device.send(reset), "Refused: number already used");
  CHECK_EQ(platform.resets, 1);
  CHECK_STR(device.http("reset?" + sign("reset", 2)), "200 {\"value\": \"ok\"}");
  CHECK_STR(device.http("reset?" + sign("reset", 2)), "403 {\"value\": \"Refused: number already used\"}");
  CHECK_EQ(platform.resets, 2);
  CHECK_STR(device.send("auth\r\n"), "lanot1 a0b1c2d3e4f5 2 key");
  // the key of the command is signed, however it is called
  const std::string arguments = sign("s", 3, "x=hello");
  CHECK_STR(device.http("api/signed"), "403 {\"value\": \"Refused: needs a signature\"}");
  CHECK_STR(device.http("api/signed?" + arguments), "200 {\"value\": \"hello\"}");
  CHECK_STR(device.send("s\r" + arguments + "\n"), "Refused: number already used");

  // changed on the way
  g_runs = 0;
  const std::string good = sign("s", 10, "x=1");
  const auto with = [&](const std::string& from, const std::string& to) {
    std::string text = good;
    text.replace(text.find(from), from.size(), to);
    return text;
  };
  CHECK_STR(device.send("s\r" + with("x=1", "x=2") + "\n"), "Refused: wrong signature");
  CHECK_STR(device.send("s\r" + with("x=1", "x") + "\n"), "Refused: wrong signature");
  CHECK_STR(device.send("s\r" + with("x=1", "x=1&y=2") + "\n"), "Refused: wrong signature");
  CHECK_STR(device.send("s\r" + with("x=1&", "") + "\n"), "Refused: wrong signature");
  CHECK_STR(device.send("s\r" + with("_n=10", "_n=11") + "\n"), "Refused: wrong signature");
  CHECK_STR(device.send("s\r" + with("_n=10", "_n=010") + "\n"), "Refused: wrong signature");
  CHECK_STR(device.send("reset\r" + good + "\n"), "Refused: wrong signature");  // for another command
  CHECK_STR(device.send("s\r" + good + "0\n"), "Refused: wrong signature");
  CHECK_STR(device.send("s\r" + good.substr(0, good.size() - 1) + "\n"), "Refused: wrong signature");
  CHECK_STR(device.send("s\r" + good.substr(0, good.size() - 1) + "g\n"), "Refused: wrong signature");
  // another key, and another device with the same key
  CHECK_STR(device.send("s\r_n=10&_mac=" + mac_of("s", "_n=10", kDevice, 1) + "\n"), "Refused: wrong signature");
  CHECK_STR(device.send("s\r_n=10&_mac=" + mac_of("s", "_n=10", "a0b1c2d3e4f6") + "\n"), "Refused: wrong signature");
  // not numbers
  for (const char* number : {"", "-1", "+11", " 11", "11 ", "1e3", "0x10", "4294967296", "99999999999999999999999"}) {
    const std::string bad = std::string("_n=") + number;
    CHECK_STR(device.send("s\r" + bad + "&_mac=" + mac_of("s", bad) + "\n"), "Refused: wrong signature");
  }
  CHECK_EQ(g_runs, 0);
  CHECK_EQ(platform.resets, 2);
  // none of that used the number, and the answer to a changed command is not one to the right one
  CHECK_STR(device.send("s\r" + good + "\n"), "1");

  // lower, equal, a gap, the edge of the window and beyond
  CHECK_STR(device.send(frame("s", 9)), "Refused: number already used");
  CHECK_STR(device.send(frame("s", 10)), "Refused: number already used");
  CHECK_STR(device.send(frame("s", 0)), "Refused: number already used");
  CHECK_STR(device.send(frame("s", 20)), "ran");
  CHECK_STR(device.send(frame("s", 15)), "Refused: number already used");
  CHECK_STR(device.send(frame("s", 20 + Authenticator::kWindow + 1)), "Refused: number too far ahead");
  CHECK_STR(device.send(frame("s", UINT32_MAX)), "Refused: number too far ahead");
  CHECK_STR(device.send(frame("s", 20 + Authenticator::kWindow)), "ran");
  CHECK_EQ(platform.locked, 0);
}

void test_end_of_numbers() {
  FakeAuthStore store = store_with_key();
  store.record.counter = UINT32_MAX - 3;
  Device device(store);
  CHECK_STR(device.send(frame("s", UINT32_MAX - 2)), "ran");
  CHECK_EQ(store.record.counter, UINT32_MAX);
  CHECK_STR(device.send(frame("s", UINT32_MAX)), "ran");
  CHECK_STR(device.send(frame("s", 0)), "Refused: number already used");
  CHECK_STR(device.send(frame("s", 1)), "Refused: number already used");
}

void test_origins() {
  FakeAuthStore store = store_with_key();
  Device device(store);
  CHECK_EQ(lanot_custom_command_register("local", LANOT_LOCAL, custom, nullptr), LANOT_OK);
  CHECK_EQ(lanot_custom_command_register("join", LANOT_SIGNED_OR_SETUP, custom, nullptr), LANOT_OK);
  platform.resets = 0;

  // the console may do everything
  for (const char* command : {"o", "s", "p", "a\rx=1\n", "local", "join a:b"}) {
    CHECK(device.send(std::string(command) + "\r\n", Origin::kConsole).compare(0, 7, "Refused") != 0);
  }
  CHECK_STR(device.send("reset\r\n", Origin::kConsole), "ok");
  CHECK_EQ(platform.resets, 1);

  // the setup network only what it is for
  CHECK_STR(device.send("p\r\n", Origin::kSetup), "ran");
  CHECK_STR(device.send("join a:b\r\n", Origin::kSetup), "join a:b");
  CHECK_STR(device.send("local\r\n", Origin::kSetup), "local");
  for (const char* command : {"s\r\n", "reset\r\n", "die\r\n", "a\rx=1\n"}) {
    CHECK_STR(device.send(command, Origin::kSetup), "Refused: needs a signature");
  }
  CHECK_STR(device.send(frame("s", 1), Origin::kSetup), "ran");

  // the network
  CHECK_STR(device.send("p\r\n"), "Refused: needs a signature");
  CHECK_STR(device.send("join a:b\r\n"), "Refused: needs a signature");
  CHECK_STR(device.send(frame("join a:b", 2)), "join a:b");
  CHECK_STR(device.send(frame("join a:b", 3).replace(5, 3, "a:c")), "Refused: wrong signature");
  CHECK_STR(device.send(frame("local", 3)), "Refused: only on the setup network or the serial console");
  CHECK_STR(device.send("a\r\n"), "ran");  // reads
  CHECK_STR(device.send("a\r_x=1&callback=f\n"), "ran");
  CHECK_STR(device.send("a\rx=1\n"), "Refused: needs a signature");
  CHECK_STR(device.send("a\rx\n"), "Refused: needs a signature");
  CHECK_STR(device.send(frame("a", 3, "x=1")), "1");

  // LANOT_KEY_OR_SETUP is the same as long as there is a key
  CHECK_EQ(lanot_custom_command_register("source", LANOT_KEY_OR_SETUP, custom, nullptr), LANOT_OK);
  CHECK_STR(device.send("source\r\n"), "Refused: needs a signature");
  CHECK_STR(device.send(frame("source", 4)), "source");
  CHECK_STR(device.send("source\r\n", Origin::kSetup), "source");
  CHECK_STR(device.send("source\r\n", Origin::kConsole), "source");
  while (lanot_custom_command_unregister(custom, nullptr) == LANOT_OK) {
  }
}

void test_no_key() {
  FakeAuthStore store;
  g_runs = 0;
  {
    Device device(store);
    CHECK_STR(device.send("auth\r\n"), "lanot1 a0b1c2d3e4f5 0 nokey");
    CHECK_STR(device.send("s\r\n"), "Refused: this device has no key yet");
    CHECK_STR(device.send("reset\r\n"), "Refused: this device has no key yet");
    // not even signed with the key that is all zeros
    Args args;
    CHECK(args.parse("_n=1", 4));
    uint8_t mac[HmacSha256::kSize];
    const uint8_t zeros[kDeviceKeySize] = {};
    sign_command(zeros, kDevice, "s", args, mac);
    CHECK_STR(device.send("s\r_n=1&_mac=" + hex(mac, sizeof mac) + "\n"), "Refused: this device has no key yet");
    CHECK_EQ(g_runs, 0);
    CHECK_STR(device.send("o\r\n"), "ran");
    CHECK_STR(device.send("p\r\n", Origin::kSetup), "ran");
    CHECK_STR(device.send("s\r\n", Origin::kConsole), "ran");
  }
  {
    // the option: as before there were keys, and only until there is one
    Device device(store, true);
    CHECK_STR(device.send("auth\r\n"), "lanot1 a0b1c2d3e4f5 0 unsigned");
    CHECK_STR(device.send("s\r\n"), "ran");
    // but not where firmware comes from
    CHECK_EQ(lanot_custom_command_register("source", LANOT_KEY_OR_SETUP, custom, nullptr), LANOT_OK);
    CHECK_STR(device.send("source\r\n"), "Refused: this device has no key yet");
    CHECK_STR(device.send("source\r\n", Origin::kSetup), "source");
    CHECK_STR(device.send("source\r\n", Origin::kConsole), "source");
    CHECK_EQ(lanot_custom_command_unregister(custom, nullptr), LANOT_OK);
    CHECK_STR(device.send(std::string("key ") + kTestKey + "\r\n"),
              "Refused: only on the setup network or the serial console");
    CHECK_STR(device.send(std::string("key ") + kTestKey + "\r\n", Origin::kConsole), "Key stored");
    CHECK_STR(device.send("s\r\n"), "Refused: needs a signature");
  }
  {
    // the same after a restart: the option never weakens a device that has a key
    Device device(store, true);
    CHECK_STR(device.send("auth\r\n"), "lanot1 a0b1c2d3e4f5 0 key");
    CHECK_STR(device.send("s\r\n"), "Refused: needs a signature");
    CHECK_STR(device.send("reset\r\n"), "Refused: needs a signature");
    CHECK_STR(device.http("reset"), "403 {\"value\": \"Refused: needs a signature\"}");
    CHECK_STR(device.send("s\r_n=1&_mac=" + std::string(64, '0') + "\n"), "Refused: wrong signature");
  }
  {
    // the storage cannot be read: a key may be there, so nothing is open
    store.readable = false;
    Device device(store, true);
    CHECK_STR(device.send("auth\r\n"), "lanot1 a0b1c2d3e4f5 0 error");
    CHECK_STR(device.send("s\r\n"), "Refused: the device cannot read its key");
    CHECK_STR(device.send(frame("s", 1)), "Refused: the device cannot read its key");
    CHECK_STR(device.send(std::string("key ") + kTestKey + "\r\n", Origin::kConsole), "Cannot read the storage");
    CHECK_STR(device.send("s\r\n", Origin::kConsole), "ran");
  }
  // before begin()
  Node root("Test", kCommands);
  Dispatcher dispatcher(root, platform);
  FrameParser parser;
  CHECK_STR(send_datagram(dispatcher, parser, "s\r\n"), "Refused: the device cannot read its key\r\n");
  CHECK_STR(send_datagram(dispatcher, parser, "auth\r\n"), "lanot1 - 0 error\r\n");
}

void test_key_command() {
  FakeAuthStore store;
  Device device(store);
  const std::string set = std::string("key ") + kTestKey + "\r\n";
  platform.logged.clear();

  // the setup page: no key yet, so it may set the first
  CHECK_STR(device.http(std::string("key?value=") + kTestKey), "403 {\"value\": \"Refused: only on the setup network or the serial console\"}");
  CHECK_STR(device.http("key", Origin::kSetup), "200 {\"value\": \"No key is set\"}");
  for (const std::string& bad : {std::string(63, 'a'), std::string(65, 'a'), std::string(63, 'a') + "g", std::string()}) {
    CHECK_STR(device.http("key?value=" + bad, Origin::kSetup), "200 {\"value\": \"A key is 64 hex digits\"}");
  }
  CHECK(!device.dispatcher.auth().has_key() && store.writes == 0);
  CHECK_STR(device.http(std::string("key?value=") + kTestKey, Origin::kSetup), "200 {\"value\": \"Key stored\"}");
  CHECK(store.record.has_key && memcmp(store.record.key, test_key(), kDeviceKeySize) == 0);
  CHECK_STR(device.send(frame("s", 1)), "ran");

  // from then on only the console may change it
  const std::string other(64, 'A');
  for (const std::string& argument : {other, std::string("none"), std::string(kTestKey)}) {
    CHECK_STR(device.send("key " + argument + "\r\n", Origin::kSetup),
              "A key is set already, it can only be changed on the serial console");
  }
  CHECK_STR(device.send("key\r\n", Origin::kConsole), "A key is set");
  CHECK_STR(device.send("key " + other + "\r\n", Origin::kConsole), "Key stored");
  CHECK_STR(device.send(frame("s", 2)), "Refused: wrong signature");
  CHECK_STR(device.send(set, Origin::kConsole), "Key stored");
  // the numbers go on, so what was sent with the first key is still used up
  CHECK_STR(device.send(frame("s", 1)), "Refused: number already used");
  CHECK_STR(device.send(frame("s", 2)), "ran");

  store.writable = false;
  CHECK_STR(device.send("key none\r\n", Origin::kConsole), "Cannot store the key");
  CHECK_STR(device.send("key " + other + "\r\n", Origin::kConsole), "Cannot store the key");
  CHECK_STR(device.send(frame("s", 3)), "ran");  // the old key is still the one
  store.writable = true;
  CHECK_STR(device.send("key none\r\n", Origin::kConsole), "Key removed");
  CHECK_STR(device.send(frame("s", 4)), "Refused: this device has no key yet");
  CHECK(!store.record.has_key);
  CHECK_STR(device.send("keys\r\n", Origin::kConsole), "");

  // no message has the key in it
  for (const std::string& line : platform.logged) CHECK(line.find("0001") == std::string::npos);

  const auto shown = [](const std::string& line) {
    std::string text;
    for (size_t i = 0; i < line.size(); ++i) text += hides_key_input(line.data(), i) ? '*' : line[i];
    return text;
  };
  CHECK_STR(shown("key 0123"), "key ****");
  CHECK_STR(shown("keys 0123"), "keys 0123");
}

// A chip that loses its power at a certain write: before it, or right after it.
class FailingStore : public FakeAuthStore {
 public:
  int fail_at = -1;  // counted from 0
  bool after = false;
  bool off = false;

  bool save_counter(uint32_t counter) override {
    if (off) return false;
    const bool now = fail_at >= 0 && writes == fail_at;
    if (now) off = true;
    if (now && !after) return false;
    return FakeAuthStore::save_counter(counter);
  }
};

void test_power_loss() {
  const int kCommandCount = 200;
  const int kWrites = 4;  // for the numbers 1, 65, 129 and 193
  for (int fail_at = -1; fail_at < kWrites; ++fail_at) {
    for (const bool after : {false, true}) {
      for (int stop_after = 0; stop_after <= kCommandCount; stop_after += fail_at < 0 ? 1 : kCommandCount) {
        FailingStore store;
        static_cast<FakeAuthStore&>(store) = store_with_key();
        store.writes = 0;
        store.fail_at = fail_at;
        store.after = after;
        int accepted = 0;
        {
          Device device(store);
          for (int i = 1; i <= kCommandCount && !store.off && (fail_at >= 0 || i <= stop_after); ++i) {
            const bool ran = device.send(frame("s", static_cast<uint64_t>(i))) == "ran";
            // With the power off in the middle of the write, the command has not run on a real chip
            if (ran) accepted = i;
          }
          if (fail_at < 0) CHECK_EQ(store.writes, (stop_after + 63) / 64);
        }
        CHECK(store.record.counter >= static_cast<uint32_t>(accepted));
        // On again: nothing that ran can run again, and the owner is not locked out
        store.off = false;
        store.fail_at = -1;
        const int writes = store.writes;
        Device device(store);
        for (const int old : {1, accepted - 1, accepted}) {
          if (old < 1 || old > accepted) continue;
          CHECK_STR(device.send(frame("s", static_cast<uint64_t>(old))), "Refused: number already used");
        }
        CHECK_EQ(store.writes, writes);  // a start without a command writes nothing
        CHECK_STR(device.send(frame("s", store.record.counter + 1)), "ran");
        CHECK_EQ(store.writes, writes + 1);
      }
    }
  }

  // It cannot write: then nothing runs, or it could run again after a restart
  FakeAuthStore store = store_with_key();
  store.writable = false;
  Device device(store);
  g_runs = 0;
  CHECK_STR(device.send(frame("s", 1)), "Refused: the device cannot store the number");
  CHECK_EQ(g_runs, 0);
  store.writable = true;
  CHECK_STR(device.send(frame("s", 1)), "ran");
}

void test_flood() {
  FakeAuthStore store = store_with_key();
  Device device(store);
  platform.logged.clear();
  platform.seconds = 100;
  const std::string wrong_mac(64, '0');
  for (int i = 0; i < 20000; ++i) {
    const std::string number = std::to_string(i % 70000);
    device.send("s\r_n=" + number + "&_mac=" + wrong_mac + "\n");
    device.send("reset\r\n");
  }
  CHECK_EQ(store.writes, 0);
  CHECK_EQ(platform.logged.size(), size_t{1});
  CHECK_STR(device.send("auth\r\n"), "lanot1 a0b1c2d3e4f5 0 key");
  CHECK_STR(device.send(frame("s", 1)), "ran");  // the owner still gets in, at once
  platform.seconds += 60;
  device.send("s\r\n");
  CHECK_EQ(platform.logged.size(), size_t{2});
  CHECK_STR(platform.logged.back(), "refused 40000 commands, the last one: needs a signature");
}

void test_schema() {
  FakeAuthStore store;
  Device device(store);
  CHECK_EQ(lanot_custom_command_register("join", LANOT_SIGNED_OR_SETUP, custom, nullptr), LANOT_OK);
  CHECK_EQ(lanot_custom_command_register("stats", LANOT_OPEN, custom, nullptr), LANOT_OK);
  StringSink sink;
  write_extended_schema(device.dispatcher, sink);
  const auto has = [&](const std::string& text) { return sink.text.find(text) != std::string::npos; };
  CHECK(has("\"command\": \"o\", \"replies\": true, \"kind\": \"read\", \"type\": \"string\", \"unit\": null, \"args\""));
  CHECK(has("\"unit\": null, \"auth\": \"signed\", \"args\""));
  CHECK(has("\"unit\": null, \"auth\": \"signed_args\", \"args\""));
  CHECK(has("\"unit\": null, \"auth\": \"signed_or_setup\", \"args\""));
  const std::string end =
      "], \"commands\": [{\"command\": \"die\", \"auth\": \"signed\"}, {\"command\": \"reset\", \"auth\": \"signed\"}, "
      "{\"command\": \"key\", \"auth\": \"local\"}, {\"command\": \"name\", \"auth\": \"signed_or_setup\"}, "
      "{\"command\": \"join\", \"auth\": \"signed_or_setup\"}, "
      "{\"command\": \"stats\", \"auth\": \"open\"}]}";
  CHECK_STR(sink.text.substr(sink.text.size() - std::min(sink.text.size(), end.size())), end);
  device.dispatcher.set_reset_enabled(false);
  sink.text.clear();
  write_extended_schema(device.dispatcher, sink);
  CHECK(!has("\"reset\"") && !has("\"die\"") && has("\"key\"") && has("\"stats\""));
  CHECK_STR(device.send(frame("reset", 1)), "");
  while (lanot_custom_command_unregister(custom, nullptr) == LANOT_OK) {
  }
}

}  // namespace

int main() {
  core_init(&platform, &hal);
  test_sha256();
  test_hmac();
  test_format();
  test_signed();
  test_end_of_numbers();
  test_origins();
  test_no_key();
  test_key_command();
  test_power_loss();
  test_flood();
  test_schema();
  return check::report();
}
