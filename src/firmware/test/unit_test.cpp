// What the golden files do not cover: limits, errors, configuration, modules, and the places where the
// C++ core differs from the Python version on purpose.
#include <cstring>
#include <memory>

#include "check.hpp"
#include "fakes.hpp"
#include "prometheus/schema.hpp"
#include "prometheus/stats.hpp"

using namespace prometheus;

extern "C" int c_module_probed;  // c_module.c

namespace {

FakePlatform platform;
FakeHal hal;

std::vector<std::string> feed(FrameParser& parser, const std::string& input) {
  std::vector<std::string> out;
  const char* data = input.data();
  size_t length = input.size();
  Frame frame;
  while (parser.next(data, length, frame)) {
    out.push_back(std::string(frame.command, frame.command_length) + "|" +
                  std::string(frame.args, frame.args_length));
  }
  return out;
}

std::string http(Dispatcher& dispatcher, const std::string& target) {
  JsonApi api(dispatcher);
  StringSink sink;
  const HttpStatus status = api.handle(target.data(), target.size(), sink);
  return std::to_string(static_cast<int>(status)) + " " + sink.text;
}

std::string udp(Dispatcher& dispatcher, const std::string& datagram) {
  FrameParser parser;
  return send_datagram(dispatcher, parser, datagram);
}

void test_frames() {
  // arguments split over reads wait for the \n
  FrameParser parser;
  CHECK_EQ(feed(parser, "bv\rval").size(), 0u);
  std::vector<std::string> frames = feed(parser, "ue=true\ncap\r\n");
  CHECK_EQ(frames.size(), 2u);
  CHECK_STR(frames.at(0), "bv|value=true");
  CHECK_STR(frames.at(1), "cap|");

  // one byte at a time
  std::string all;
  for (const char c : std::string("cap\r\n\nb\r\n")) {
    for (const std::string& frame : feed(parser, std::string(1, c))) all += frame + ";";
  }
  CHECK_STR(all, "cap|;b|;");

  // a line without \r is not a command, and does not end up in front of the next one
  CHECK_EQ(feed(parser, "junk\n").size(), 0u);
  frames = feed(parser, "cap\r\n");
  CHECK_EQ(frames.size(), 1u);
  CHECK_STR(frames.at(0), "cap|");

  // exactly full, one too long, and working again afterwards
  frames = feed(parser, "8\r" + std::string(kMaxFrame - 2, 'x') + "\n");
  CHECK_EQ(frames.size(), 1u);
  CHECK_EQ(frames.at(0).size(), kMaxFrame);
  CHECK_EQ(parser.dropped(), 0u);
  CHECK_EQ(feed(parser, "8\r" + std::string(kMaxFrame - 1, 'x') + "\n").size(), 0u);
  CHECK_EQ(parser.dropped(), 1u);
  CHECK_EQ(feed(parser, std::string(5000, 'y')).size(), 0u);
  CHECK_EQ(feed(parser, "\r").size(), 0u);
  frames = feed(parser, "\ncap\r\n");
  CHECK_EQ(frames.size(), 1u);
  CHECK_EQ(parser.dropped(), 2u);

  // a command without \n runs at once, and only once when the \n comes later
  frames = feed(parser, "a\r\ncap\r");
  CHECK_EQ(frames.size(), 2u);
  CHECK_STR(frames.at(1), "cap|");
  CHECK_EQ(feed(parser, "").size(), 0u);
  CHECK_EQ(feed(parser, "\n").size(), 0u);
  // the second \r belongs to the arguments
  CHECK_EQ(feed(parser, "a\rb\r").size(), 0u);
  frames = feed(parser, "\n");
  CHECK_EQ(frames.size(), 1u);
  CHECK_STR(frames.at(0), "a|b\r");
}

void test_args() {
  Args args;
  CHECK(args.parse("n=-12&bad=1x&big=99999999999&flag&t=TRUE&one=1&truex=truex&empty=", 65));
  int32_t number = 7;
  CHECK_EQ(lanot_args_int(&args, "n", &number), LANOT_OK);
  CHECK_EQ(number, -12);
  CHECK_EQ(lanot_args_int(&args, "bad", &number), LANOT_ERR_INVALID_ARG);
  CHECK_EQ(lanot_args_int(&args, "big", &number), LANOT_ERR_INVALID_ARG);
  CHECK_EQ(lanot_args_int(&args, "empty", &number), LANOT_ERR_INVALID_ARG);
  CHECK_EQ(lanot_args_int(&args, "missing", &number), LANOT_ERR_NOT_FOUND);
  CHECK_EQ(number, -12);
  CHECK_EQ(lanot_args_int(&args, "flag", &number), LANOT_OK);
  CHECK_EQ(number, 1);

  bool value = false;
  CHECK_EQ(lanot_args_bool(&args, "t", &value), LANOT_OK);
  CHECK(value);
  CHECK_EQ(lanot_args_bool(&args, "one", &value), LANOT_OK);
  CHECK(!value);
  CHECK_EQ(lanot_args_bool(&args, "flag", &value), LANOT_OK);
  CHECK(value);
  CHECK_EQ(lanot_args_bool(&args, "truex", &value), LANOT_OK);
  CHECK(!value);
  CHECK_EQ(lanot_args_bool(&args, "empty", &value), LANOT_OK);
  CHECK(!value);
  CHECK_EQ(lanot_args_bool(&args, "missing", &value), LANOT_ERR_NOT_FOUND);
  CHECK(lanot_args_str(&args, "flag") == nullptr);
  CHECK(lanot_args_has(&args, "flag"));

  std::string many;
  for (size_t i = 0; i < kMaxArgs; ++i) many += (i != 0 ? "&k" : "k") + std::to_string(i);
  CHECK(args.parse(many.data(), many.size()));
  CHECK_EQ(args.size(), kMaxArgs);
  many += "&k0=again";  // a repeated key takes no extra room
  CHECK(args.parse(many.data(), many.size()));
  CHECK_STR(args.string("k0"), "again");
  many += "&more";
  CHECK(!args.parse(many.data(), many.size()));
  CHECK_EQ(args.size(), 0u);
  const std::string too_long(kMaxFrame + 1, 'x');
  CHECK(!args.parse(too_long.data(), too_long.size()));
  CHECK(args.parse(too_long.data(), kMaxFrame));
}

void test_json() {
  const auto json = [](const std::vector<std::string>& pieces) {
    StringSink sink;
    Reply reply(sink, ReplyFormat::kJson);
    reply.begin_string();
    for (const std::string& piece : pieces) reply.write(piece.data(), piece.size());
    reply.end_string();
    return sink.text;
  };
  CHECK_STR(json({"\xe2", "\x82", "\xac"}), "{\"value\": \"\\u20ac\"}");  // split inside a character
  CHECK_STR(json({"\x08\x0c"}), "{\"value\": \"\\b\\f\"}");
  // invalid UTF-8: stray, cut off, overlong, surrogate, beyond Unicode
  CHECK_STR(json({"\x80z"}), "{\"value\": \"\\ufffdz\"}");
  CHECK_STR(json({"\xe2\x82"}), "{\"value\": \"\\ufffd\"}");
  CHECK_STR(json({"\xe2\x82z"}), "{\"value\": \"\\ufffdz\"}");
  CHECK_STR(json({"\xc0\xaf"}), "{\"value\": \"\\ufffd\"}");
  CHECK_STR(json({"\xed\xa0\x80"}), "{\"value\": \"\\ufffd\"}");
  CHECK_STR(json({"\xf7\xbf\xbf\xbf"}), "{\"value\": \"\\ufffd\"}");
  CHECK_STR(json({}), "{\"value\": \"\"}");

  StringSink sink;
  Reply reply(sink, ReplyFormat::kJson, "f");
  reply.integer(INT64_MIN);
  reply.integer(1);  // only the first answer counts
  reply.string("x");
  CHECK_STR(sink.text, "f({\"value\": -9223372036854775808})");

  StringSink nan;
  Reply nan_reply(nan, ReplyFormat::kJson);
  nan_reply.number(strtod("nan", nullptr));
  CHECK_STR(nan.text, "{\"value\": null}");

  char small[4];
  BufferSink buffer(small, sizeof small);
  buffer.write("abc");
  CHECK_STR(buffer.data(), "abc");
  CHECK(!buffer.overflowed());
  buffer.write("d");
  CHECK_STR(buffer.data(), "abc");
  CHECK(buffer.overflowed());
}

void test_nodes() {
  Node root("Root");
  Node a("A");
  Node b("B");
  CHECK_EQ(root.register_child(nullptr, "a", root), LANOT_ERR_INVALID_ARG);
  CHECK_EQ(root.register_child(nullptr, "", a), LANOT_ERR_INVALID_ARG);
  CHECK_EQ(root.register_child(nullptr, "a.b", a), LANOT_ERR_INVALID_ARG);
  CHECK_EQ(root.register_child(nullptr, "a/b", a), LANOT_ERR_INVALID_ARG);
  CHECK_EQ(root.register_child(nullptr, "a234567890123456789012345", a), LANOT_ERR_INVALID_ARG);
  CHECK_EQ(root.register_child("12345678", "a", a), LANOT_ERR_INVALID_ARG);
  CHECK_EQ(root.register_child("1234567", "a2345678901234567890123", a), LANOT_OK);
  CHECK_EQ(root.register_child(nullptr, "again", a), LANOT_ERR_INVALID_STATE);
  CHECK_EQ(a.register_child(nullptr, "root", root), LANOT_ERR_INVALID_ARG);
  CHECK_EQ(a.register_child(nullptr, "b", b), LANOT_OK);
  CHECK(root.next(&root) == &a);
  CHECK(a.next(&root) == &b);
  CHECK(b.next(&root) == nullptr);
  CHECK(b.next(&a) == nullptr);
  a.detach();
  CHECK(root.first_child() == nullptr);
  CHECK(b.parent() == &a);

  // depth is limited, also when a whole subtree is added
  std::vector<std::unique_ptr<Node>> chain;
  Node* parent = &root;
  for (size_t i = 0; i < kMaxDepth; ++i) {
    chain.push_back(std::make_unique<Node>("C"));
    CHECK_EQ(parent->register_child(nullptr, "a2345678901234567890123", *chain.back()), LANOT_OK);
    parent = chain.back().get();
  }
  char path[kMaxPath];
  CHECK_EQ(parent->logical_path(path, sizeof path), 4 + kMaxDepth * kMaxName);
  Node extra("D");
  CHECK_EQ(parent->register_child(nullptr, "x", extra), LANOT_ERR_INVALID_SIZE);
  CHECK_EQ(chain[kMaxDepth - 2]->register_child(nullptr, "x", a), LANOT_ERR_INVALID_SIZE);
  CHECK_EQ(chain[kMaxDepth - 3]->register_child(nullptr, "x", a), LANOT_OK);
}

lanot_err_t returns_error(lanot_node_t*, const lanot_args_t*, lanot_reply_t*) { return LANOT_ERR_TIMEOUT; }
lanot_err_t answers_twice(lanot_node_t*, const lanot_args_t*, lanot_reply_t* reply) {
  lanot_reply_str(reply, "one");
  lanot_reply_str(reply, "two");
  return LANOT_OK;
}
lanot_err_t forgets_end(lanot_node_t*, const lanot_args_t*, lanot_reply_t* reply) {
  lanot_reply_begin(reply);
  lanot_reply_write(reply, "open", 4);
  return LANOT_OK;
}
lanot_err_t removes_itself(lanot_node_t* node, const lanot_args_t*, lanot_reply_t* reply) {
  static_cast<Node*>(node)->detach();
  lanot_reply_str(reply, "gone");
  return LANOT_OK;
}

const lanot_command_t kOdd[] = {
    {"error", "e", true, LANOT_OPEN, returns_error, LANOT_READ, LANOT_TYPE_INT, nullptr, nullptr},
    {"missing", "m", true, LANOT_OPEN, nullptr, LANOT_READ, LANOT_TYPE_INT, nullptr, nullptr},
    {"twice", "t", true, LANOT_OPEN, answers_twice, LANOT_READ, LANOT_TYPE_STRING, nullptr, nullptr},
    {"muted", "q", false, LANOT_OPEN, answers_twice, LANOT_ACTION, LANOT_TYPE_NONE, nullptr, nullptr},
    {"open", "o", true, LANOT_OPEN, forgets_end, LANOT_READ, LANOT_TYPE_STRING, nullptr, nullptr},
    {"remove", "r", true, LANOT_OPEN, removes_itself, LANOT_ACTION, LANOT_TYPE_STRING, nullptr, nullptr},
    LANOT_COMMAND_END,
};

bool custom(void* ctx, const char* command, const lanot_args_t* args, lanot_reply_t* reply) {
  ++*static_cast<int*>(ctx);
  if (strcmp(command, "rescan") == 0) return true;
  if (strncmp(command, "connect ", 8) != 0) return false;
  lanot_reply_str(reply, lanot_args_has(args, "x") ? "with x" : command + 8);
  return true;
}

void test_dispatcher() {
  Node root("Root");
  Node odd("Odd", kOdd);
  CHECK_EQ(root.register_child("o", "odd", odd), LANOT_OK);
  Dispatcher dispatcher(root, platform);

  platform.logged.clear();
  CHECK_STR(udp(dispatcher, "oe\r\n"), "");
  CHECK_STR(http(dispatcher, "api/odd/error"), "200 {\"value\": null}");
  CHECK_EQ(platform.logged.size(), 2u);
  CHECK_STR(platform.logged.at(0), "command oe failed: error 0x107");
  CHECK_STR(udp(dispatcher, "om\r\n"), "");
  CHECK_STR(udp(dispatcher, "ot\r\n"), "one\r\n");
  CHECK_STR(udp(dispatcher, "oq\r\n"), "");
  CHECK_STR(udp(dispatcher, "oo\r\n"), "open\r\n");
  CHECK_STR(http(dispatcher, "api/odd/open"), "200 {\"value\": \"open\"}");
  CHECK_STR(http(dispatcher, "api/odd/muted"), "200 {\"value\": null}");
  // by command key as well; the Python version runs the command and then answers 404
  CHECK_STR(http(dispatcher, "oq"), "200 {\"value\": null}");

  // custom commands
  int calls = 0;
  CHECK_STR(udp(dispatcher, "rescan\r\n"), "");
  CHECK_STR(http(dispatcher, "rescan"), "404 ");
  CHECK_EQ(lanot_custom_command_register(nullptr, LANOT_OPEN, custom, &calls), LANOT_ERR_INVALID_ARG);
  CHECK_EQ(lanot_custom_command_register("rescan", LANOT_OPEN, custom, &calls), LANOT_OK);
  CHECK_EQ(lanot_custom_command_register("connect", LANOT_OPEN, custom, &calls), LANOT_OK);
  CHECK_STR(udp(dispatcher, "rescan\r\n"), "");
  CHECK_STR(http(dispatcher, "rescan"), "200 {\"value\": null}");
  CHECK_STR(udp(dispatcher, "connect a:b\r\n"), "a:b\r\n");
  CHECK_STR(udp(dispatcher, "connect a:b\rx\n"), "with x\r\n");
  CHECK_STR(udp(dispatcher, "connected\r\n"), "");
  CHECK_STR(udp(dispatcher, "connec\r\n"), "");
  CHECK_STR(udp(dispatcher, "cap\r\n"), "oe om oq oo or ot\r\n");
  CHECK_STR(udp(dispatcher, std::string(kMaxCommandLine, 'a') + "\r\n"), "");
  CHECK_STR(udp(dispatcher, std::string("connect \0x\r\n", 12)), "");
  CHECK_EQ(calls, 4);
  CHECK_EQ(lanot_custom_command_unregister(custom, &calls), LANOT_OK);
  CHECK_EQ(lanot_custom_command_unregister(custom, &calls), LANOT_OK);
  CHECK_EQ(lanot_custom_command_unregister(custom, &calls), LANOT_ERR_NOT_FOUND);
  CHECK_STR(udp(dispatcher, "connect a:b\r\n"), "");

  // the callback goes into the answer, so it is checked
  CHECK_STR(http(dispatcher, "version?callback=alert(1)//"), "400 ");
  CHECK_STR(http(dispatcher, "version?callback="), "400 ");
  CHECK_STR(http(dispatcher, "version?callback"), "400 ");
  CHECK_STR(http(dispatcher, "version?callback=" + std::string(kMaxCallback, 'a')), "400 ");
  CHECK_STR(http(dispatcher, "version?callback=a[0].b"), "200 a[0].b({\"value\": \"1.2.3/4.5.6\"})");

  // reset and die, from someone who may. auth_test.cpp has who that is
  const auto console = [](Dispatcher& to, const std::string& datagram) {
    FrameParser parser;
    return send_datagram(to, parser, datagram, Origin::kConsole);
  };
  platform.resets = platform.stops = 0;
  CHECK_STR(console(dispatcher, "reset\r\n"), "ok\r\n");
  CHECK_STR(console(dispatcher, "die\r\n"), "ok\r\n");
  CHECK_EQ(platform.resets, 1);
  CHECK_EQ(platform.stops, 1);
  DispatcherOptions options;
  options.reset_enabled = false;
  Dispatcher locked(root, platform, options);
  CHECK_STR(console(locked, "reset\r\ndie\r\n"), "");
  CHECK_EQ(platform.resets, 1);
  CHECK_EQ(platform.stops, 1);
  locked.set_reset_enabled(true);
  CHECK_STR(console(locked, "reset\r\n"), "ok\r\n");
  locked.set_reset_enabled(false);
  CHECK_STR(console(locked, "reset\r\n"), "");
  CHECK_EQ(platform.resets, 2);

  // left out on purpose
  for (const char* command : {"eval 1+1", "ls", "ls /", "pwd", "cd /", "remove x", "shell", "tftpd", "quit"}) {
    CHECK_STR(udp(dispatcher, std::string(command) + "\r\n"), "");
  }

  platform.has_free_space = false;
  CHECK_STR(udp(dispatcher, "sysinfo\r\n"), "Not implemented for this platform\r\n");
  platform.has_free_space = true;

  // the table follows the tree, also when a command changes it
  CHECK_STR(udp(dispatcher, "or\r\n"), "gone\r\n");
  CHECK_STR(udp(dispatcher, "cap\r\n"), "\r\n");
  CHECK_STR(http(dispatcher, "schema"), "200 {}");
  CHECK_STR(http(dispatcher, "schemauri"), "200 []");
  CHECK_EQ(platform.locked, 0);
}

void test_table_limits() {
  static const lanot_command_t kLongKey[] = {
      {"a", "12345678", true, LANOT_OPEN, returns_error, LANOT_READ, LANOT_TYPE_INT, nullptr, nullptr},
      {"b", "123456789", true, LANOT_OPEN, returns_error, LANOT_READ, LANOT_TYPE_INT, nullptr, nullptr},
      LANOT_COMMAND_END,
  };
  Node root("Root");
  Node node("Long", kLongKey);
  CHECK_EQ(root.register_child("1234567", "n", node), LANOT_OK);
  CommandTable table;
  CHECK(table.stale());
  CHECK_EQ(table.rebuild(root), LANOT_ERR_INVALID_SIZE);
  CHECK(!table.stale());
  CHECK_EQ(table.size(), 1u);

  // more commands than fit: the first ones keep working
  Node full("Full");
  std::vector<std::unique_ptr<Node>> nodes;
  for (size_t i = 0; i < kMaxCommands / 6 + 1; ++i) {
    nodes.push_back(std::make_unique<Node>("Odd", kOdd));
    const std::string name = "n" + std::to_string(i);
    CHECK_EQ(full.register_child(name.c_str(), name.c_str(), *nodes.back()), LANOT_OK);
  }
  CHECK_EQ(table.rebuild(full), LANOT_ERR_NO_MEM);
  CHECK_EQ(table.size(), kMaxCommands);
  CHECK(table.find_key("n0t", 3) != nullptr);
  platform.logged.clear();
  Dispatcher dispatcher(full, platform);
  CHECK_STR(udp(dispatcher, "n0t\r\n"), "one\r\n");
  CHECK_EQ(platform.logged.size(), 1u);
}

const char kConfig[] =
    "# a test device\r\n"
    "device = nodetest\n"
    "board=breadboard\n"
    "\n"
    "[Led blue_led]\n"
    "prefix = b\n"
    "pin = led0\n"
    "inverted = true\n"
    "state = false\n"
    "  [ Adc   light ]  \n"
    "; no prefix\n"
    "pin = adc0\n"
    "[Digital off]\n"
    "enabled = no\n"
    "pin = nowhere\n"
    "[Digital button]\n"
    "prefix = s\n"
    "pin = gpio5";

const char kBoard[] =
    "board = breadboard\n"
    "# pins\n"
    "led0 = 2\n"
    "adc0 = 36\r\n"
    "i2c0.sda = 21\n";

void test_config() {
  ConfigError error;
  BoardProfile board;
  CHECK_EQ(board.parse(kBoard, strlen(kBoard), &error), LANOT_OK);
  CHECK_STR(board.name(), "breadboard");
  CHECK_EQ(board.size(), 3u);
  int gpio = -1;
  CHECK_EQ(board.find("i2c0.sda", &gpio), LANOT_OK);
  CHECK_EQ(gpio, 21);
  CHECK_EQ(board.find("gpio17", &gpio), LANOT_OK);
  CHECK_EQ(gpio, 17);
  CHECK_EQ(board.find("i2c0.scl", &gpio), LANOT_ERR_NOT_FOUND);
  CHECK_EQ(board.find("gpio", &gpio), LANOT_ERR_NOT_FOUND);
  CHECK_EQ(board.find("gpio1000", &gpio), LANOT_ERR_NOT_FOUND);
  const BoardPin pins[] = {{"ow0", 4}, {"dht0", 16}};
  CHECK_EQ(board.load("static", pins, 2), LANOT_OK);
  CHECK_EQ(board.find("ow0", &gpio), LANOT_OK);
  CHECK_EQ(gpio, 4);
  for (const char* bad : {"led0 = 2\nled0 = 3", "led0", "led0 = x", "led0 = -1", "led0 = 200", "gpio4 = 5",
                          "a b = 1", "board =", "a23456789012345678 = 1", "= 4"}) {
    CHECK(board.parse(bad, strlen(bad), &error) != LANOT_OK);
    CHECK(error.message != nullptr);
    CHECK_EQ(board.size(), 0u);
  }

  DeviceConfig config;
  CHECK_EQ(config.parse(kConfig, strlen(kConfig), &error), LANOT_OK);
  CHECK_STR(config.get("device"), "nodetest");
  CHECK_STR(config.get("board"), "breadboard");
  CHECK(config.get("pin") == nullptr);
  CHECK_EQ(config.module_count(), 4u);
  CHECK_STR(config.module_type(1), "Adc");
  CHECK_STR(config.module_name(1), "light");
  CHECK(config.module_option(1, "prefix") == nullptr);
  CHECK_STR(config.module_option(3, "pin"), "gpio5");
  CHECK(config.module_enabled(0));
  CHECK(!config.module_enabled(2));

  const struct {
    const char* text;
    size_t line;
  } bad[] = {{"a = 1\nb", 2},         {"[Led]", 1},          {"[Led a", 1},          {"\n[Led a.b]", 2},
             {"[Led a]\n[Adc a]", 2}, {"a = 1\n\na = 2", 3}, {"[Led a]\nx=1\nx=1", 3}, {"[Led a]\nprefix = a b", 2},
             {"[Led a]\nenabled = maybe", 2}, {"[", 1},      {"]", 1},                {"= 1", 1}};
  for (const auto& test : bad) {
    CHECK(config.parse(test.text, strlen(test.text), &error) != LANOT_OK);
    CHECK_EQ(error.line, test.line);
    CHECK_EQ(config.module_count(), 0u);
  }
  CHECK_EQ(config.parse("a\0=1", 4, &error), LANOT_ERR_INVALID_ARG);
  CHECK_EQ(config.parse("", 0, nullptr), LANOT_OK);
  const std::string full(kMaxConfigText, '#');
  CHECK_EQ(config.parse(full.data(), full.size(), &error), LANOT_OK);
  CHECK_EQ(config.parse((full + "#").data(), full.size() + 1, &error), LANOT_ERR_INVALID_SIZE);
  std::string many;
  for (size_t i = 0; i <= kMaxNodes; ++i) many += "[A n" + std::to_string(i) + "]\n";
  CHECK_EQ(config.parse(many.data(), many.size(), &error), LANOT_ERR_NO_MEM);
  many.clear();
  for (size_t i = 0; i <= kMaxConfigOptions; ++i) many += "k" + std::to_string(i) + "=1\n";
  CHECK_EQ(config.parse(many.data(), many.size(), &error), LANOT_ERR_NO_MEM);
}

void test_modules() {
  CHECK_EQ(lanot_register_builtin_modules(), LANOT_OK);
  CHECK_EQ(lanot_register_builtin_modules(), LANOT_ERR_INVALID_STATE);
  // registered itself before main, see c_module.c
  CHECK(find_module("CModule") != nullptr);
  CHECK(module_at(module_count()) == nullptr);

  ConfigError error;
  BoardProfile board;
  CHECK_EQ(board.parse(kBoard, strlen(kBoard), &error), LANOT_OK);
  DeviceConfig config;
  CHECK_EQ(config.parse(kConfig, strlen(kConfig), &error), LANOT_OK);
  Node root("Device");
  Dispatcher dispatcher(root, platform);
  hal.analog[36] = 1234;
  {
    ModuleManager modules(root);
    CHECK_EQ(modules.load(config, board), LANOT_OK);
    CHECK_EQ(modules.status(0), LANOT_OK);
    CHECK_EQ(modules.status(2), LANOT_ERR_NOT_SUPPORTED);
    CHECK_EQ(modules.status(4), LANOT_ERR_NOT_FOUND);
    CHECK_STR(udp(dispatcher, "cap\r\n"), "b0 b1 bv r sv\r\n");
    CHECK_EQ(static_cast<int>(hal.modes[2]), static_cast<int>(LANOT_GPIO_OUTPUT));
    CHECK_EQ(static_cast<int>(hal.modes[5]), static_cast<int>(LANOT_GPIO_INPUT));
    CHECK(hal.levels[2]);  // state = false on an inverted pin
    CHECK_STR(udp(dispatcher, "bv\r\nb1\r\nbv\r\nr\r\n"), "False\r\nTrue\r\n1234\r\n");
    CHECK(!hal.levels[2]);

    // a hardware error gives no answer, rather than a wrong one
    hal.broken = true;
    CHECK_STR(udp(dispatcher, "bv\r\nr\r\nb0\r\n"), "");
    hal.broken = false;

    // loading again starts from nothing
    CHECK_EQ(modules.load(config, board), LANOT_OK);
    CHECK_STR(udp(dispatcher, "cap\r\n"), "b0 b1 bv r sv\r\n");

    StringSink sink;
    write_extended_schema(dispatcher, sink);
    CHECK_STR(sink.text,
              "{\"version\": 1, \"device\": \"Device\", \"nodes\": ["
              "{\"path\": \"root.blue_led\", \"class\": \"Led\", \"methods\": ["
              "{\"name\": \"off\", \"url\": \"api/blue_led/off\", \"command\": \"b0\", \"replies\": false, "
              "\"kind\": \"action\", \"type\": \"none\", \"unit\": null, \"args\": []}, "
              "{\"name\": \"on\", \"url\": \"api/blue_led/on\", \"command\": \"b1\", \"replies\": false, "
              "\"kind\": \"action\", \"type\": \"none\", \"unit\": null, \"args\": []}, "
              "{\"name\": \"value\", \"url\": \"api/blue_led/value\", \"command\": \"bv\", \"replies\": true, "
              "\"kind\": \"write\", \"type\": \"bool\", \"unit\": null, \"args\": ["
              "{\"name\": \"value\", \"type\": \"bool\", \"required\": false, \"unit\": null}]}]}, "
              "{\"path\": \"root.light\", \"class\": \"Adc\", \"methods\": ["
              "{\"name\": \"read\", \"url\": \"api/light/read\", \"command\": \"r\", \"replies\": true, "
              "\"kind\": \"read\", \"type\": \"int\", \"unit\": null, \"args\": []}]}, "
              "{\"path\": \"root.button\", \"class\": \"Digital\", \"methods\": ["
              "{\"name\": \"value\", \"url\": \"api/button/value\", \"command\": \"sv\", \"replies\": true, "
              "\"kind\": \"read\", \"type\": \"bool\", \"unit\": null, \"args\": []}]}], "
              "\"commands\": [{\"command\": \"die\", \"auth\": \"signed\"}, {\"command\": \"reset\", \"auth\": \"signed\"}, "
              "{\"command\": \"key\", \"auth\": \"local\"}, {\"command\": \"name\", \"auth\": \"signed_or_setup\"}, "
              "{\"command\": \"rescan\", \"auth\": \"open\"}]}");
  }
  CHECK_STR(udp(dispatcher, "cap\r\n"), "\r\n");

  // one bad module does not stop the others, and leaves no nodes behind
  const char partly[] =
      "[Nothing a]\n[Led b]\npin = missing\n[Led c]\n[Led d]\npin = gpio1\ninverted = perhaps\n"
      "[Adc e]\nprefix = e\npin = gpio1\n[CModule f]\nprefix = f\nfail = true\n[CModule g]\nprefix = g\n";
  CHECK_EQ(config.parse(partly, strlen(partly), &error), LANOT_OK);
  {
    ModuleManager modules(root);
    CHECK_EQ(modules.load(config, board), LANOT_ERR_NOT_FOUND);
    CHECK_EQ(modules.status(0), LANOT_ERR_NOT_FOUND);
    CHECK_EQ(modules.status(1), LANOT_ERR_NOT_FOUND);
    CHECK_EQ(modules.status(2), LANOT_ERR_NOT_FOUND);
    CHECK_EQ(modules.status(3), LANOT_ERR_INVALID_ARG);
    CHECK_EQ(modules.status(4), LANOT_OK);
    CHECK_EQ(modules.status(5), LANOT_FAIL);
    CHECK_EQ(modules.status(6), LANOT_OK);
    // CModule creates a node with a child; the failed one is gone
    CHECK_EQ(c_module_probed, 1);
    CHECK_STR(udp(dispatcher, "cap\r\n"), "er gn hn\r\n");
    CHECK_STR(http(dispatcher, "api/g/child/name"), "200 {\"value\": \"child\"}");
    CHECK_STR(http(dispatcher, "api/g/name"), "200 {\"value\": \"g\"}");
  }
  CHECK_EQ(c_module_probed, 0);
  CHECK(root.first_child() == nullptr);

  // registration rules
  static const auto probe = [](const lanot_config_t*, lanot_node_t*) -> lanot_err_t { return LANOT_OK; };
  static const lanot_module_t old_abi = {"OldAbi", 1, LANOT_ABI_VERSION + 1, probe, nullptr, nullptr, nullptr};
  static const lanot_module_t v1 = {"Versioned", 1, LANOT_ABI_VERSION, probe, nullptr, nullptr, nullptr};
  static const lanot_module_t v2 = {"Versioned", 2, LANOT_ABI_VERSION, probe, nullptr, nullptr, nullptr};
  static const lanot_module_t no_probe = {"NoProbe", 1, LANOT_ABI_VERSION, nullptr, nullptr, nullptr, nullptr};
  static const lanot_module_t bad_name = {"bad name", 1, LANOT_ABI_VERSION, probe, nullptr, nullptr, nullptr};
  CHECK_EQ(lanot_module_register(&old_abi), LANOT_ERR_INVALID_VERSION);
  CHECK_EQ(lanot_module_register(&no_probe), LANOT_ERR_INVALID_ARG);
  CHECK_EQ(lanot_module_register(&bad_name), LANOT_ERR_INVALID_ARG);
  CHECK_EQ(lanot_module_register(&v1), LANOT_OK);
  CHECK_EQ(lanot_module_register(&v2), LANOT_OK);
  CHECK(find_module("Versioned") == &v2);
  CHECK_EQ(lanot_module_register(&v1), LANOT_ERR_INVALID_STATE);

  // the node pool
  std::vector<lanot_node_t*> nodes;
  lanot_node_t* node = nullptr;
  for (size_t i = 0; i < kMaxNodes; ++i) {
    CHECK_EQ(lanot_node_create(&root, &v2, ("n" + std::to_string(i)).c_str(), nullptr, nullptr, &node), LANOT_OK);
    nodes.push_back(node);
  }
  CHECK_EQ(lanot_node_create(&root, &v2, "n0", nullptr, nullptr, &node), LANOT_ERR_INVALID_STATE);
  CHECK_EQ(lanot_node_create(&root, &v2, "more", nullptr, nullptr, &node), LANOT_ERR_NO_MEM);
  CHECK(node == nullptr);
  for (lanot_node_t* created : nodes) CHECK_EQ(lanot_node_destroy(created), LANOT_OK);
  CHECK_EQ(lanot_node_destroy(nodes.front()), LANOT_ERR_INVALID_ARG);
  CHECK_EQ(lanot_node_destroy(&root), LANOT_ERR_INVALID_ARG);
}

void test_stats() {
  const auto stats = [](const MemoryStats& memory, const std::vector<TaskStats>& tasks) {
    StringSink sink;
    Reply reply(sink, ReplyFormat::kText);
    write_stats(memory, tasks.data(), tasks.size(), reply);
    return sink.text;
  };
  CHECK_STR(stats({191234, 180112, 110580, 0}, {{"console", 3912}, {"net", 2204}}),
            "191234 free, 180112 lowest, 110580 largest block; unused stack: console 3912, net 2204\r\n");
  // as on ESP8266, without memory to list the tasks, and with a name that has no end
  CHECK_STR(stats({35000, 30000, 0, 48000}, {}), "35000 free, 30000 lowest, 48000 with instruction memory\r\n");
  CHECK_STR(stats({1, 0, 0, 0}, {{"0123456789abcdefghijkl", 4000000000u}}),
            "1 free, 0 lowest; unused stack: 0123456789abcdef 4000000000\r\n");
  StringSink sink;
  Reply reply(sink, ReplyFormat::kText);
  const TaskStats net = {"net", 2204};
  write_stats({1, 0, 0, 0}, &net, 1, reply, [](lanot_reply_t* more) { lanot_reply_write(more, "; and more", 10); });
  CHECK_STR(sink.text, "1 free, 0 lowest; unused stack: net 2204; and more\r\n");
}

}  // namespace

int main() {
  core_init(&platform, &hal);
  test_frames();
  test_args();
  test_json();
  test_nodes();
  test_dispatcher();
  test_table_limits();
  test_config();
  test_modules();
  test_stats();
  return check::report();
}
