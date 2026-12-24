// Compares the C++ core with the MicroPython implementation, using the files written by dump_golden.py:
// builds the same node tree, checks the command table and URLs, and replays every request.
//
//   golden_test <localtest|nodetest|quirks|values> <golden file>
//   golden_test <localtest|nodetest|quirks|server> <golden file> --sockets
//
// With --sockets the requests go over real connections to a NetworkServer.
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>

#include "check.hpp"
#include "fakes.hpp"
#include "server_rig.hpp"

using namespace prometheus;

namespace {

// --- Stand-ins for the nodes in the Python trees. Command names and data values are what counts. ---

lanot_err_t nothing(lanot_node_t*, const lanot_args_t*, lanot_reply_t*) { return LANOT_OK; }

template <bool kValue>
lanot_err_t reply_bool(lanot_node_t*, const lanot_args_t*, lanot_reply_t* reply) {
  lanot_reply_bool(reply, kValue);
  return LANOT_OK;
}

lanot_err_t reply_zero(lanot_node_t*, const lanot_args_t*, lanot_reply_t* reply) {
  lanot_reply_int(reply, 0);
  return LANOT_OK;
}

template <char const* kText>
lanot_err_t reply_text(lanot_node_t*, const lanot_args_t*, lanot_reply_t* reply) {
  lanot_reply_str(reply, kText);
  return LANOT_OK;
}

lanot_err_t echo(lanot_node_t*, const lanot_args_t* args, lanot_reply_t* reply) {
  const char* text = lanot_args_str(args, "input");
  if (text != nullptr) {
    lanot_reply_str(reply, text);
  } else if (lanot_args_has(args, "input")) {
    lanot_reply_bool(reply, true);
  }
  return LANOT_OK;
}

extern const char kTest[] = "test";
extern const char kDht[] = "0c0";
extern const char kRed[] = "red";
extern const char kPlain[] = "plain";
extern const char kZeta[] = "zeta";
extern const char kShadowed[] = "never reached, the built-in command wins";
extern const char kDie[] = "a registered command comes before die and reset";

constexpr lanot_command_t silent(const char* name, const char* data) {
  return {name, data, false, nothing, LANOT_ACTION, LANOT_TYPE_NONE, nullptr, nullptr};
}
constexpr lanot_command_t reads(const char* name, const char* data, lanot_handler_t handler = nothing) {
  return {name, data, true, handler, LANOT_READ, LANOT_TYPE_STRING, nullptr, nullptr};
}

// The tables are deliberately not sorted by name: the core has to do that.
const lanot_command_t kLocalTest[] = {
    reads("test8", "8", echo), reads("test1", "1", reply_bool<true>), reads("test2", "2", reply_bool<false>),
    reads("test3", "3"),       silent("test4", "4"),                  reads("test5", "5", reply_zero),
    reads("test7", "7", reply_text<kTest>), reads("test6", "6", reply_text<kTest>), LANOT_COMMAND_END};
const lanot_command_t kDht11[] = {silent("measure", "m"), reads("temperature", "t", reply_zero),
                                  reads("humidity", "h", reply_zero), reads("value", "v", reply_text<kDht>),
                                  LANOT_COMMAND_END};
const lanot_command_t kSsd1306[] = {reads("text", "t"), LANOT_COMMAND_END};
const lanot_command_t kValueOnly[] = {reads("value", "v"), LANOT_COMMAND_END};
const lanot_command_t kAds1115[] = {reads("read", "v"), LANOT_COMMAND_END};
const lanot_command_t kNano[] = {silent("digital_out", "do"), reads("digital_in", "di"), reads("infrain", "ii"),
                                 silent("infraout", "io"), LANOT_COMMAND_END};
const lanot_command_t kRgbLed[] = {reads("colour", "c", reply_text<kRed>), LANOT_COMMAND_END};
const lanot_command_t kPlainNode[] = {reads("first", "a", reply_text<kPlain>),
                                      reads("shadowed", "uptime", reply_text<kShadowed>), LANOT_COMMAND_END};
const lanot_command_t kHub[] = {silent("poke", "p"), LANOT_COMMAND_END};
const lanot_command_t kQuirks[] = {reads("zeta", "a", reply_text<kZeta>), silent("alpha", "z"),
                                   reads("die", "die", reply_text<kDie>), LANOT_COMMAND_END};
const lanot_command_t kLowDigital[] = {reads("value", "v", reply_bool<false>), LANOT_COMMAND_END};

class Tree {
 public:
  Node& root(const char* class_name, const lanot_command_t* commands) {
    nodes_.push_back(std::make_unique<Node>(class_name, commands));
    return *nodes_.back();
  }
  Node& add(Node& parent, const char* prefix, const char* name, const char* class_name,
            const lanot_command_t* commands) {
    Node& node = root(class_name, commands);
    CHECK_EQ(parent.register_child(prefix, name, node), LANOT_OK);
    return node;
  }

 private:
  std::vector<std::unique_ptr<Node>> nodes_;
};

void module(Node& parent, const char* type, const char* name, const char* options) {
  CHECK_EQ(start_module(parent, type, name, options), LANOT_OK);
}

Node& localtest(Tree& tree) {
  Node& root = tree.root("LocalTest", kLocalTest);
  module(root, "Digital", "digital0", "prefix = t\npin = gpio0");
  module(root, "Led", "blue_led", "prefix = b\npin = gpio14");
  module(root, "Led", "red_led", "prefix = r\npin = gpio15");
  tree.add(root, "d", "dht11", "Dht11", kDht11);
  module(root, "Adc", "hygrometer", "prefix = h\npin = gpio36");
  return root;
}

Node& nodetest(Tree& tree) {
  // `rescan` of Esp8266Pcb is missing in the Python version too: commands are looked up by exact class name.
  Node& root = tree.root("NodeTest", nullptr);
  module(root, "Adc", "adc1", "prefix = a\npin = gpio36");
  tree.add(root, "ss", "ssd", "SSD1306", kSsd1306);
  tree.add(root, "ds", "ds1307", "DS1307", kValueOnly);
  tree.add(root, "cc", "ccs811", "Ccs811", kValueOnly);
  tree.add(root, "ad", "ads", "ADS1115", kAds1115);
  tree.add(root, "na", "nano", "NanoI2C", kNano);
  tree.add(root, "bm", "bmp280", "Bmp280", kValueOnly);
  tree.add(root, "hd", "hdc1080", "Hdc1080", kValueOnly);
  tree.add(root, "d", "dht11", "Dht11", kDht11);
  return root;
}

Node& quirks(Tree& tree) {
  Node& root = tree.root("Quirks", kQuirks);
  module(root, "Led", "led1", "prefix = l\npin = gpio1");
  module(root, "Led", "led2", "pin = gpio2\ninverted = true\nstate = true");
  module(root, "Led", "led3", "prefix = x\npin = gpio3");
  module(root, "Led", "led4", "pin = gpio4\ninverted = true\nstate = false");
  tree.add(root, nullptr, "rgb1", "RgbLed", kRgbLed);
  tree.add(root, "w", "rgb2", "RgbLed", kRgbLed);
  tree.add(root, nullptr, "rgb3", "RgbLed", kRgbLed);
  module(root, "Digital", "bare1", "prefix =\npin = gpio5");
  module(root, "Digital", "bare2", "pin = gpio6\ninverted = true");
  tree.add(root, nullptr, "plain", "Plain", kPlainNode);
  Node& hub = tree.add(root, "h", "hub", "Hub", kHub);
  Node& inner = tree.add(hub, "i", "inner", "Hub", kHub);
  module(inner, "Adc", "adc", "prefix = j\npin = gpio32");
  module(hub, "Adc", "root", "prefix = q\npin = gpio33");
  Node& subroot = tree.add(root, "s", "subroot", "Hub", kHub);
  module(subroot, "Adc", "a", "prefix = n\npin = gpio34");
  module(root, "Adc", "suba", "prefix = m\npin = gpio35");
  module(root, "Digital", "root", "prefix = o\npin = gpio7");
  tree.add(root, "g", "again", "Led", find_module("Led")->commands);
  module(root, "Led", "last", "prefix = z\npin = gpio9");
  tree.add(root, "k", "again", "Digital", kLowDigital);
  return root;
}

// --- Golden files ---

std::string escape(const std::string& data) {
  std::string out;
  for (const char c : data) {
    const unsigned char byte = static_cast<unsigned char>(c);
    if (c == '\\') {
      out += "\\\\";
    } else if (c == '\r') {
      out += "\\r";
    } else if (c == '\n') {
      out += "\\n";
    } else if (byte >= 0x20 && byte < 0x7f) {
      out += c;
    } else {
      char text[8];
      snprintf(text, sizeof text, "\\x%02x", byte);
      out += text;
    }
  }
  return out;
}

std::string unescape(const std::string& text) {
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    if (text[i] != '\\') {
      out += text[i];
      continue;
    }
    const char kind = text.at(++i);
    if (kind == 'x') {
      out += static_cast<char>(strtol(text.substr(i + 1, 2).c_str(), nullptr, 16));
      i += 2;
    } else {
      out += kind == 'r' ? '\r' : kind == 'n' ? '\n' : kind;
    }
  }
  return out;
}

std::string trim_end(std::string text) {
  while (!text.empty() && text.back() == ' ') text.pop_back();
  return text;
}

std::string run_http(JsonApi& api, const std::string& target) {
  StringSink sink;
  const HttpStatus status = api.handle(target.data(), target.size(), sink);
  return std::to_string(static_cast<int>(status)) + " " + sink.text;
}

std::string run_args(const std::string& text) {
  Args args;
  CHECK(args.parse(text.data(), text.size()));
  std::string out;
  for (size_t i = 0; i < args.size(); ++i) {
    if (i != 0) out += " ";
    out += "[" + std::string(args.key(i)) + "]";
    if (args.value(i) != nullptr) out += "=[" + std::string(args.value(i)) + "]";
  }
  return out;
}

std::string run_frames(const std::string& input) {
  FrameParser parser;
  std::string out;
  const auto add = [&](const Frame& frame) {
    if (!out.empty()) out += " ";
    out += "[" + std::string(frame.command, frame.command_length) + "][" +
           std::string(frame.args, frame.args_length) + "]";
  };
  const char* data = input.data();
  size_t length = input.size();
  Frame frame;
  while (parser.next(data, length, frame)) add(frame);
  return out;
}

std::string run_float(const std::string& text) {
  const double value = strtod(text.c_str(), nullptr);
  StringSink plain;
  StringSink json;
  Reply plain_reply(plain, ReplyFormat::kText);
  Reply json_reply(json, ReplyFormat::kJson);
  plain_reply.number(value);
  json_reply.number(value);
  return plain.text.substr(0, plain.text.size() - 2) + " " + json.text;
}

std::string table_line(const CommandEntry& entry) {
  char path[kMaxPath];
  entry.node->logical_path(path, sizeof path);
  return std::string("command ") + entry.key + " " + entry.node->class_name() + " " + path + " " +
         entry.command->name + (entry.command->replies ? " reply" : " silent");
}

std::string url_line(const CommandEntry& entry) {
  char url[kMaxUrl];
  entry.url(url, sizeof url);
  return std::string("url ") + url + " " + entry.key;
}

}  // namespace

int main(int argc, char** argv) {
  const bool sockets = argc == 4 && strcmp(argv[3], "--sockets") == 0;
  if (argc != 3 && !sockets) {
    printf("usage: golden_test <tree> <golden file> [--sockets]\n");
    return 2;
  }
  std::ifstream file(argv[2]);
  if (!file) {
    printf("cannot open %s\n", argv[2]);
    return 2;
  }

  FakePlatform platform;
  FakeHal hal;
  core_init(&platform, &hal);
  CHECK_EQ(lanot_register_builtin_modules(), LANOT_OK);

  const std::string name = argv[1];
  Tree tree;
  Node* root = nullptr;
  if (name == "localtest" || name == "server") root = &localtest(tree);
  if (name == "nodetest") root = &nodetest(tree);
  if (name == "quirks") root = &quirks(tree);
  if (name == "values") root = &tree.root("Unused", nullptr);
  if (root == nullptr) {
    printf("no tree %s\n", argv[1]);
    return 2;
  }

  Dispatcher dispatcher(*root, platform);
  JsonApi api(dispatcher);
  FrameParser parser;
  CommandTable table;
  CHECK_EQ(table.rebuild(*root), LANOT_OK);

  ServerOptions options = loopback_options();
  options.http_header_pause = 20;
  NetworkServer server(dispatcher, *root, options);
  std::unique_ptr<TestClient> udp;
  std::unique_ptr<TestClient> tcp;
  if (sockets) {
    CHECK(server.start());
    udp = std::make_unique<TestClient>(SOCK_DGRAM, server.udp_port());
    tcp = std::make_unique<TestClient>(SOCK_STREAM, server.tcp_port());
  }

  size_t commands = 0;
  size_t urls = 0;
  int requests = 0;
  std::string line;
  while (std::getline(file, line)) {
    const size_t space = line.find(' ');
    const std::string kind = line.substr(0, space);
    const std::string input = space == std::string::npos ? "" : unescape(line.substr(space + 1));
    if (kind == "command") {
      CHECK_STR(commands < table.size() ? table_line(table[commands]) : "", line);
      ++commands;
      continue;
    }
    if (kind == "url") {
      CHECK_STR(urls < table.size() ? url_line(table[urls]) : "", line);
      ++urls;
      continue;
    }

    std::string actual;
    if (kind == "udp") {
      actual = sockets ? exchange(server, *udp, input) : send_datagram(dispatcher, parser, input);
    } else if (kind == "http") {
      actual = sockets ? http_result(http_get(server, input)) : run_http(api, input);
    } else if (kind == "tcp" && sockets) {
      actual = exchange(server, *tcp, input);
    } else if (kind == "raw" && sockets) {
      actual = http_request(server, input);
    } else if (kind == "args") {
      actual = run_args(input);
    } else if (kind == "frames") {
      actual = run_frames(input);
    } else if (kind == "float") {
      actual = run_float(input);
    } else {
      check::that(false, argv[2], 0, "unknown line: " + line);
      continue;
    }
    ++requests;
    std::string expected;
    CHECK(static_cast<bool>(std::getline(file, expected)));
    actual = trim_end("  < " + escape(actual));
    check::that(actual == expected, argv[2], requests,
                line + "\n    C++    " + actual + "\n    Python " + expected);
  }
  if (name != "server") {
    CHECK_EQ(commands, table.size());
    CHECK_EQ(urls, table.size());
  }
  CHECK(requests > 0);
  CHECK_EQ(platform.locked, 0);
  printf("%s: %zu commands, %zu urls, %d requests\n", argv[1], commands, urls, requests);
  return check::report();
}
