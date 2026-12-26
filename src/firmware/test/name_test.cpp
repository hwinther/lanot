// The name of one device: what is allowed, that it survives a restart, who may set it, and that it comes through every
// transport as it was written.
#include <cstring>
#include <string>

#include "check.hpp"
#include "fakes.hpp"
#include "prometheus/auth.hpp"
#include "prometheus/device_name.hpp"
#include "prometheus/schema.hpp"

using namespace prometheus;

namespace {

constexpr char kDevice[] = "a0b1c2d3e4f5";
const std::string kNorwegian = u8"Bl\u00e5b\u00e6r p\u00e5 kj\u00f8kkenet \u00c6\u00d8\u00c5";

FakePlatform platform;
FakeHal hal;
std::string g_changed;
int g_changes = 0;

struct Device {
  Device(FakeAuthStore& keys, FakeNameStore& names, bool allow_unsigned = false)
      : root("NodeTest"), dispatcher(root, platform) {
    dispatcher.auth().begin(keys, kDevice, allow_unsigned);
    dispatcher.name().begin(names, [](const char* name) {
      g_changed = name;
      ++g_changes;
    });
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
  std::string schema() {
    StringSink sink;
    write_extended_schema(dispatcher, sink);
    return sink.text;
  }

  Node root;
  Dispatcher dispatcher;
};

// The arguments with a signature by the key 00 01 02 ...
std::string signed_arguments(const std::string& command, const std::string& arguments, uint32_t number,
                             ArgsFormat format = ArgsFormat::kFrame) {
  uint8_t key[kDeviceKeySize];
  for (size_t i = 0; i < sizeof key; ++i) key[i] = static_cast<uint8_t>(i);
  const std::string all = arguments + (arguments.empty() ? "" : "&") + "_n=" + std::to_string(number);
  Args args;
  CHECK(args.parse(all.data(), all.size(), format));
  uint8_t mac[HmacSha256::kSize];
  sign_command(key, kDevice, command.c_str(), args, mac);
  std::string out = all + "&_mac=";
  char digits[3];
  for (const uint8_t byte : mac) {
    snprintf(digits, sizeof digits, "%02x", byte);
    out += digits;
  }
  return out;
}

FakeAuthStore with_key() {
  FakeAuthStore store;
  store.record.has_key = true;
  for (size_t i = 0; i < kDeviceKeySize; ++i) store.record.key[i] = static_cast<uint8_t>(i);
  return store;
}

std::string encoded(const std::string& text) {
  std::string out;
  char digits[4];
  for (const char c : text) {
    snprintf(digits, sizeof digits, "%%%02X", static_cast<unsigned char>(c));
    out += digits;
  }
  return out;
}

void test_rules() {
  const auto good = [](const std::string& name) { return device_name_problem(name.c_str()) == nullptr; };
  for (const std::string& name :
       {std::string("Stue"), std::string("a"), std::string("Stue, vinduet (2. etg.) & <b>"), std::string("a=b&c"), kNorwegian,
        std::string(48, 'x'), std::string(u8"\u5ba2\u5385"), std::string(u8"Drivhus \U0001F331"), std::string(u8"Sma\u030a rom"),
        std::string(u8"\u0414\u0430\u0447\u0430")}) {
    CHECK(good(name));
  }
  std::string letters;
  for (int i = 0; i < 24; ++i) letters += u8"\u00e6";
  CHECK(good(letters) && !good(letters + "x"));
  CHECK(!good("") && !good(" a") && !good("a ") && !good(std::string(49, 'x')));

  // Control characters, what turns the text around it, and what nobody sees
  for (const char* bad : {"\t", "\n", "\r", "\x01", "\x1b", "\x7f", u8"\u0085", u8"\u00a0", u8"\u00ad", u8"\u061c", u8"\u200b",
                          u8"\u200d", u8"\u200e", u8"\u200f", u8"\u2028", u8"\u202a", u8"\u202e", u8"\u2060", u8"\u2066", u8"\u2069",
                          u8"\u3000", u8"\ufeff", u8"\ue000", u8"\uffff", u8"\U000E0041", u8"\U0010FFFD"}) {
    CHECK(!good(std::string("a") + bad + "b"));
  }
  // Not UTF-8: Latin-1, cut off, too long a form, half of a pair, and beyond the last character
  for (const char* bad : {"\xe5", "bl\xe5", "a\xc3", "\xc0\xaf", "\xed\xa0\xbd", "\xf4\x90\x80\x80", "\xf0\x9f\x8c", "\x80"}) {
    CHECK(!good(bad));
    CHECK_STR(device_name_problem(bad), "A name has to be UTF-8");
  }
}

void test_stored() {
  FakeAuthStore keys;
  FakeNameStore names;
  g_changes = 0;
  {
    Device device(keys, names);
    CHECK_STR(device.send("name\r\n"), "None");
    CHECK_STR(device.http("name"), "200 {\"value\": null}");
    CHECK_STR(device.send("name " + kNorwegian + "\r\n", Origin::kConsole), "ok");
    CHECK_STR(names.stored, kNorwegian);
    CHECK_STR(g_changed, kNorwegian);
    CHECK_STR(device.send("name\r\n"), kNorwegian);
    // The same again writes nothing
    CHECK_STR(device.send("name  " + kNorwegian + "  \r\n", Origin::kConsole), "ok");
    CHECK_EQ(names.writes, 1);
    CHECK_EQ(g_changes, 1);
  }
  {
    Device device(keys, names);  // after a restart
    CHECK_STR(device.send("name\r\n"), kNorwegian);
    // What is refused changes nothing
    CHECK_STR(device.send("name " + std::string(49, 'x') + "\r\n", Origin::kConsole),
              u8"A name has at most 48 bytes, and letters like \u00e6 take two or more");
    CHECK_STR(device.send("name " + std::string(100, 'x') + "\r\n", Origin::kConsole).substr(0, 27), "A name has at most 48 bytes");
    CHECK_STR(device.send("name a\tb\r\n", Origin::kConsole), "A name cannot have control or invisible characters");
    CHECK_STR(device.send("name bl\xe5\r\n", Origin::kConsole), "A name has to be UTF-8");
    names.writable = false;
    CHECK_STR(device.send("name Bod\r\n", Origin::kConsole), "Cannot store the name");
    names.writable = true;
    CHECK_STR(device.send("name\r\n"), kNorwegian);
    CHECK_EQ(names.writes, 1);
    CHECK_EQ(g_changes, 1);
  }
  // Three ways to remove it
  for (const char* command : {"name none\r\n", "name \r\n", "name\rvalue=\n"}) {
    Device device(keys, names);
    CHECK_STR(device.send("name Bod\r\n", Origin::kConsole), "ok");
    CHECK_STR(device.send(command, Origin::kConsole), "ok");
    CHECK_STR(device.send("name\r\n"), "None");
    CHECK_STR(names.stored, "");
    CHECK_STR(g_changed, "");
  }
  // From a firmware that allowed something else, or damaged
  for (const std::string& stored : {std::string("a\nb"), std::string("\xff"), std::string(200, 'x') + u8"\u202e", std::string(" ")}) {
    names.stored = stored;
    Device device(keys, names);
    const std::string name = device.dispatcher.name().get();
    CHECK(name.empty() || device_name_problem(name.c_str()) == nullptr);
  }
  // Without a store, as in a firmware that does not start it
  Node root("NodeTest");
  Dispatcher dispatcher(root, platform);
  FrameParser parser;
  CHECK_STR(send_datagram(dispatcher, parser, "name\r\nname x\r\n", Origin::kConsole), "None\r\nCannot store the name\r\n");
}

void test_who() {
  FakeNameStore names;
  {
    FakeAuthStore keys;  // no key
    Device device(keys, names);
    const std::string refused = "Refused: this device has no key yet";
    CHECK_STR(device.send("name Bod\r\n"), refused);
    CHECK_STR(device.send("name\rvalue=Bod\n"), refused);
    CHECK_STR(device.http("name?value=Bod"), "403 {\"value\": \"" + refused + "\"}");
    // Not a way around it: these remove the name too
    for (const char* command : {"name \r\n", "name none\r\n", "name\rvalue=\n", "name\rvalue\n"}) CHECK_STR(device.send(command), refused);
    CHECK_EQ(names.writes, 0);
    CHECK_STR(device.send("name Bod\r\n", Origin::kSetup), "ok");
    CHECK_STR(device.http("name?value=" + encoded(kNorwegian), Origin::kSetup), "200 {\"value\": \"ok\"}");
    CHECK_STR(device.send("name\r\n"), kNorwegian);  // reading is open
    CHECK_STR(device.send("name\rx=1\n"), kNorwegian);
    CHECK_STR(device.send("names\r\n"), "");
  }
  {
    FakeAuthStore keys;
    Device device(keys, names, true);  // allow_unsigned, and no key
    CHECK_STR(device.send("name Bod\r\n"), "ok");
    CHECK_STR(device.http("name"), "200 {\"value\": \"Bod\"}");
  }
  for (const bool allow_unsigned : {false, true}) {
    FakeAuthStore keys = with_key();
    Device device(keys, names, allow_unsigned);
    const std::string refused = "Refused: needs a signature";
    CHECK_STR(device.send("name Loft\r\n"), refused);
    CHECK_STR(device.http("name?value=Loft"), "403 {\"value\": \"" + refused + "\"}");
    CHECK_STR(device.send("name Loft\r\n", Origin::kSetup), "ok");
    CHECK_STR(device.send("name Bod\r\n", Origin::kConsole), "ok");

    // Signed, over UDP and TCP in both forms, and over HTTP
    const std::string word = "name " + kNorwegian;
    CHECK_STR(device.send(word + "\r" + signed_arguments(word, "", 1) + "\n"), "ok");
    CHECK_STR(device.send("name\r\n"), kNorwegian);
    CHECK_STR(device.send("name\r" + signed_arguments("name", "value=Loft", 2) + "\n"), "ok");
    CHECK_STR(device.send("name\r\n"), "Loft");
    CHECK_STR(device.http("name?" + signed_arguments("name", "value=" + encoded(kNorwegian), 3, ArgsFormat::kUrl)),
              "200 {\"value\": \"ok\"}");
    CHECK_STR(device.send("name\r\n"), kNorwegian);
    // A signature for one name is not one for another, and it works once
    std::string other = "name\r" + signed_arguments("name", "value=Loft", 4) + "\n";
    other.replace(other.find("Loft"), 4, "Bod1");
    CHECK_STR(device.send(other), "Refused: wrong signature");
    const std::string once = "name\r" + signed_arguments("name", "value=", 5) + "\n";
    CHECK_STR(device.send(once), "ok");
    CHECK_STR(device.send("name\r\n"), "None");
    CHECK_STR(device.send(once), "Refused: number already used");
  }
}

void test_published() {
  FakeAuthStore keys;
  FakeNameStore names;
  Device device(keys, names);
  const std::string uname = device.send("uname\r\n");
  const std::string before = device.schema();
  CHECK_STR(before.substr(0, 50), "{\"version\": 1, \"device\": \"NodeTest\", \"nodes\": [], ");
  CHECK_STR(device.send(u8"name St\u00f8 \"2\" \U0001F331\r\n", Origin::kConsole), "ok");
  const std::string after = device.schema();
  const std::string added = "\"name\": \"St\\u00f8 \\\"2\\\" \\ud83c\\udf31\", ";
  CHECK_STR(after.substr(0, 37 + added.size()), "{\"version\": 1, \"device\": \"NodeTest\", " + added);
  // Nothing else has changed, and `uname` is what the hub compares
  CHECK_STR(after.substr(0, 37) + after.substr(37 + added.size()), before);
  CHECK_STR(device.send("uname\r\n"), uname);
  CHECK(uname.find(" NodeTest ") != std::string::npos);
}

}  // namespace

int main() {
  core_init(&platform, &hal);
  test_rules();
  test_stored();
  test_who();
  test_published();
  return check::report();
}
