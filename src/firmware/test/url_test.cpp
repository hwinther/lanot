// Percent-decoding of HTTP arguments. C++ only: the Python version does not decode, so none of this is in the golden
// files. Those still show that requests without a % get the same answers as before.
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "fakes.hpp"
#include "server_rig.hpp"

using namespace prometheus;

namespace {

FakePlatform platform;
FakeHal hal;
int g_calls = 0;

lanot_err_t echo(lanot_node_t*, const lanot_args_t* args, lanot_reply_t* reply) {
  ++g_calls;
  lanot_reply_str(reply, lanot_args_str(args, "x"));
  return LANOT_OK;
}

const lanot_command_t kCommands[] = {{"echo", "e", true, LANOT_OPEN, echo, LANOT_READ, LANOT_TYPE_STRING, nullptr, nullptr},
                                     LANOT_COMMAND_END};

struct Device {
  Device() : root("Root"), node("Echo", kCommands), dispatcher(root, platform) {
    CHECK_EQ(root.register_child("", "text", node), LANOT_OK);
  }
  std::string http(const std::string& target) {
    StringSink sink;
    const HttpStatus status = JsonApi(dispatcher).handle(target.data(), target.size(), sink);
    return std::to_string(static_cast<int>(status)) + " " + sink.text;
  }
  // What the command gets for ?x=<value>, as the JSON string of the answer; empty when it is refused with 400.
  std::string value(const std::string& encoded) {
    const int before = g_calls;
    const std::string answer = http("api/text/echo?x=" + encoded);
    const std::string begin = "200 {\"value\": ";
    if (answer.compare(0, begin.size(), begin) == 0) {
      CHECK_EQ(g_calls, before + 1);
      return answer.substr(begin.size(), answer.size() - begin.size() - 1);
    }
    CHECK_STR(answer, "400 ");
    CHECK_EQ(g_calls, before);  // a refused request runs nothing
    return "";
  }
  Node root;
  Node node;
  Dispatcher dispatcher;
};

void test_values() {
  Device device;
  const std::vector<std::pair<std::string, std::string>> cases = {
      {"a%20b", "\"a b\""},
      {"a+b", "\"a+b\""},  // not a space
      {"a%2Bb%2bb", "\"a+b+b\""},
      {"%26%3D%3F%23%25", "\"&=?#%\""},
      {"a=b%3Dc", "\"a=b=c\""},
      {"%2541", "\"%41\""},  // decoded once
      {"%22%5C%2F%27%3C%3E", "\"\\\"\\\\/'<>\""},
      {"%C3%A6%c3%b8%C3%a5", "\"\\u00e6\\u00f8\\u00e5\""},
      {"%E2%82%AC%F0%9F%98%80", "\"\\u20ac\\ud83d\\ude00\""},
      {"\xc3%A6", "\"\\u00e6\""},     // half of it encoded
      {"%C3\xa6", "\"\\u00e6\""},
      {"%C2%A0%7E", "\"\\u00a0~\""},  // the first after the control characters
      {"%E2%80%A8", "\"\\u2028\""},   // ends a line in old JavaScript, so it has to stay escaped
      {"", "\"\""},
      // malformed
      {"%", ""}, {"a%", ""}, {"%4", ""}, {"%zz", ""}, {"%4z", ""}, {"%z4", ""}, {"%%41", ""}, {"% 41", ""},
      {"%u00e6", ""}, {"%-1", ""}, {"%+1", ""}, {"%0x", ""},
      // control characters
      {"%00", ""}, {"a%00b", ""}, {"%0A", ""}, {"%0D%0a", ""}, {"%09", ""}, {"%1F", ""}, {"%7F", ""},
      {"%C2%80", ""}, {"%C2%9F", ""}, {"\t%20", ""},
      // not UTF-8: stray, cut off, overlong, surrogate, beyond Unicode, Latin-1
      {"%80", ""}, {"%C3", ""}, {"%E2%82", ""}, {"%C3z", ""}, {"%C3\xc3", ""},
      {"%C0%80", ""}, {"%C0%AF", ""}, {"%E0%80%AF", ""},
      {"%ED%A0%80", ""}, {"%F4%90%80%80", ""}, {"%F8%88%80%80%80", ""}, {"%FF", ""}, {"bl%E5", ""}, {"bl\xe5", ""},
      // as before
      {"\xc3\xa6\x7f\x01\t", "\"\\u00e6\\u007f\\u0001\\t\""},
  };
  for (const auto& item : cases) CHECK_STR(device.value(item.first), item.second);
}

void test_names() {
  Device device;
  CHECK_STR(device.http("api/text/echo?%78=1"), "200 {\"value\": \"1\"}");
  CHECK_STR(device.http("api/text/echo?x=1&%78=2"), "200 {\"value\": \"2\"}");  // one argument, the last value
  CHECK_STR(device.http("api/text/echo?x=1%26x%3D2"), "200 {\"value\": \"1&x=2\"}");
  CHECK_STR(device.http("api/text/echo?x%3D1"), "200 {\"value\": null}");  // a flag with the name "x=1"
  // also in arguments that the command does not know
  for (const char* query : {"x=1&y=%", "x=1&%", "%zz=1&x=1", "x=1&%00", "x=1&y=%FF", "x=1&%ff=1"}) {
    CHECK_STR(device.http(std::string("api/text/echo?") + query), "400 ");
  }
  CHECK_STR(device.http("version?x=%"), "400 ");
  CHECK_STR(device.http("schema?x=%"), "400 ");

  // the callback is checked after decoding
  CHECK_STR(device.http("e?x=1&callback=a%5B0%5D.b"), "200 a[0].b({\"value\": \"1\"})");
  CHECK_STR(device.http("e?x=1&%63allback=f"), "200 f({\"value\": \"1\"})");
  CHECK_STR(device.http("e?x=1&callback=alert%281%29"), "400 ");
  CHECK_STR(device.http("e?x=1&callback=f%2F%2F"), "400 ");
}

void test_path() {
  Device device;
  g_calls = 0;
  for (const char* path : {"api/text/%65cho", "api/text%2Fecho", "api%2Ftext%2Fecho", "%65", "e%3Fx=1", "%",
                           "api/text/echo%00", "version%20", "%73chema"}) {
    CHECK_STR(device.http(path), "404 ");
  }
  CHECK_EQ(g_calls, 0);
}

void test_limits() {
  Device device;
  const auto repeat = [](const std::string& text, size_t count) {
    std::string result;
    for (size_t i = 0; i < count; ++i) result += text;
    return result;
  };
  const size_t space = kMaxFrame - 2;  // after "x="
  CHECK_STR(device.value(std::string(space, 'a')), "\"" + std::string(space, 'a') + "\"");
  CHECK_STR(device.value(std::string(space + 1, 'a')), "");
  // counted as sent, not as decoded
  CHECK_STR(device.value(repeat("%41", space / 3)), "\"" + std::string(space / 3, 'A') + "\"");
  CHECK_STR(device.value(repeat("%41", space / 3 + 1)), "");
  std::string many = "x=1";
  for (size_t i = 1; i < kMaxArgs; ++i) many += "&%6B" + std::to_string(i);
  CHECK_STR(device.http("e?" + many), "200 {\"value\": \"1\"}");
  CHECK_STR(device.http("e?" + many + "&%6B1"), "200 {\"value\": \"1\"}");
  CHECK_STR(device.http("e?" + many + "&%6D"), "400 ");
}

// The framed protocol is the same as in Python.
void test_frames() {
  Device device;
  FrameParser parser;
  CHECK_STR(send_datagram(device.dispatcher, parser, "e\rx=a%20b+%zz%\n"), "a%20b+%zz%\r\n");
  CHECK_STR(send_datagram(device.dispatcher, parser, "e\r%78=1\n"), "None\r\n");
}

void test_server() {
  Device device;
  ServerOptions options = loopback_options();
  {
    NetworkServer server(device.dispatcher, device.root, options);
    CHECK(server.start());
    CHECK_STR(http_result(http_get(server, "api/text/echo?x=bl%C3%A5%20b%C3%A6r")),
              "200 {\"value\": \"bl\\u00e5 b\\u00e6r\"}");
    CHECK_STR(http_result(http_get(server, "api/text/echo?x=%zz")), "400 ");
    CHECK_STR(http_result(http_get(server, "favicon.ico?x=%")), "400 ");
    CHECK_STR(http_result(http_get(server, "schema/v2?%63allback=f")), "400 ");
    CHECK_STR(http_result(http_get(server, "api/text%2Fecho?x=1")), "404 ");
    // the longest answer that arguments can give: every byte escaped
    const size_t space = kMaxFrame - 2;
    const std::string quotes = http_result(http_get(server, "e?x=" + std::string(space, '"')));
    CHECK_EQ(quotes.size(), std::string("200 {\"value\": \"\"}").size() + 2 * space);
    const std::string controls = http_result(http_get(server, "e?x=" + std::string(space, '\x01')));
    CHECK_STR(controls, "500 ");  // six bytes for each, as before
    std::string letters;
    while (letters.size() < space) letters += "\xc3\xa6";
    const std::string text = http_result(http_get(server, "e?x=" + letters));
    CHECK_EQ(text.size(), std::string("200 {\"value\": \"\"}").size() + 3 * space);
  }
  options.cross_origin = false;
  NetworkServer server(device.dispatcher, device.root, options);
  CHECK(server.start());
  g_calls = 0;
  CHECK_STR(http_result(http_get(server, "e?x=1&callback=f")), "403 ");
  CHECK_STR(http_result(http_get(server, "e?x=1&%63allbac%6B=f")), "403 ");
  CHECK_EQ(g_calls, 0);
}

// Whatever comes in, the answer is 200 with printable ASCII or 400, and the sanitizers have nothing to say.
void test_random_input() {
  Device device;
  std::mt19937 random(20261224);
  const std::vector<std::string> pieces = {"%", "%4", "%41", "%C3", "%A6", "%c3%a6", "%00", "%22", "%5C", "%F0%9F",
                                           "%98%80", "x=", "&", "=", "+", "x", "\xc3", "\xa6", "a", "%26", "%zz"};
  int accepted = 0;
  for (int i = 0; i < 50000; ++i) {
    std::string query = "x=";
    for (size_t count = random() % 8; count > 0; --count) query += pieces[random() % pieces.size()];
    const std::string answer = device.http("api/text/echo?" + query);
    if (answer == "400 ") continue;
    ++accepted;
    CHECK_STR(answer.substr(0, 14), "200 {\"value\": ");
    for (const char c : answer) CHECK(c >= 0x20 && c < 0x7F);
  }
  CHECK(accepted > 1000);
}

}  // namespace

int main() {
  core_init(&platform, &hal);
  test_values();
  test_names();
  test_path();
  test_limits();
  test_frames();
  test_server();
  test_random_input();
  return check::report();
}
