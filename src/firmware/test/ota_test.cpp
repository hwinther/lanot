// The commands for updates, and what may be installed: ota_commands.c and prometheus_ota/update_rules.hpp.
#include <cstring>

#include "fakes.hpp"
#include "check.hpp"
#include "prometheus/schema.hpp"
#include "prometheus_ota/update_rules.hpp"

namespace {

using namespace prometheus;
using namespace prometheus::ota;

std::string g_source;
int g_starts = 0;
lanot_ota_start_t g_result = LANOT_OTA_STARTED;
lanot_ota_status_t g_status = {};
bool g_on_trial = false;

}  // namespace

lanot_err_t lanot_ota_set_source(const char* url) {
  char out[kMaxSourceUrl];
  if (!make_source_url(url, "esp32", "nodemcu-32s", out)) return LANOT_ERR_INVALID_ARG;
  g_source = out;
  return LANOT_OK;
}
lanot_ota_start_t lanot_ota_start(void) {
  ++g_starts;
  return g_result;
}
void lanot_ota_get_status(lanot_ota_status_t* status) { *status = g_status; }
bool lanot_ota_on_trial(void) { return g_on_trial; }

namespace {

std::string source(const char* url) {
  char out[kMaxSourceUrl];
  strcpy(out, "untouched");
  const bool ok = make_source_url(url, "esp32c6", "esp32-c6-devkitc-1", out);
  CHECK_EQ(ok, out[0] != '\0');
  return out;
}

void test_source() {
  CHECK_STR(source("https://example.com/fw.ota.bin"), "https://example.com/fw.ota.bin");
  CHECK_STR(source("https://example.com:8443/{target}/fw-{target}.bin?a=1&b=%20"),
            "https://example.com:8443/esp32c6/fw-esp32c6.bin?a=1&b=%20");
  CHECK_STR(source("https://example.com/{board}/fw-{target}-{board}.bin"),
            "https://example.com/esp32-c6-devkitc-1/fw-esp32c6-esp32-c6-devkitc-1.bin");
  CHECK_STR(source("https://example.com"), "https://example.com");
  for (const char* bad : {"", "http://example.com/x", "HTTPS://example.com/x", "https://", "https:///x", "https://:443/x",
                          "example.com/x", "ftp://example.com/x", "https://user:password@example.com/x",
                          "https://{target}.example.com/x", "https://{board}.example.com/x", "https://example.com/{Board}",
                          "https://example.com/a b", "https://example.com/{chip}",
                          "https://example.com/a\r\nX: y", "https://example.com/\xc3\xa6", "https://example.com/#x"}) {
    CHECK_STR(source(bad), "");
  }
  const std::string prefix = "https://example.com/";
  CHECK_STR(source((prefix + std::string(kMaxSourceUrl - 1 - prefix.size(), 'a')).c_str()),
            prefix + std::string(kMaxSourceUrl - 1 - prefix.size(), 'a'));
  CHECK_STR(source((prefix + std::string(kMaxSourceUrl - prefix.size(), 'a')).c_str()), "");
  CHECK_STR(source((prefix + std::string(kMaxSourceUrl - 7 - prefix.size(), 'a') + "{target}").c_str()), "");
  // It is the length with the 18 characters of the name that counts
  CHECK(source((prefix + std::string(kMaxSourceUrl - 19 - prefix.size(), 'a') + "{board}").c_str()) != "");
  CHECK_STR(source((prefix + std::string(kMaxSourceUrl - 18 - prefix.size(), 'a') + "{board}").c_str()), "");
}

void test_http_source() {
  char out[kMaxSourceUrl];
  CHECK(make_source_url("http://192.0.2.1/fw-{target}-{board}.bin", "esp8266", "lanot-pcb-rev-c", out, Scheme::kHttp));
  CHECK_STR(out, "http://192.0.2.1/fw-esp8266-lanot-pcb-rev-c.bin");
  for (const char* bad : {"https://192.0.2.1/x", "http://", "http:///x", "http://user@192.0.2.1/", "http://a/b c"}) {
    CHECK(!make_source_url(bad, "esp8266", "b", out, Scheme::kHttp));
  }
  HttpUrl url;
  CHECK(split_http_url("http://example.com:8000/a/b?c", url));
  CHECK_STR(url.host, "example.com");
  CHECK_EQ(url.port, uint16_t{8000});
  CHECK_STR(url.path, "/a/b?c");
  CHECK(split_http_url("http://192.0.2.1", url));
  CHECK_EQ(url.port, uint16_t{80});
  CHECK_STR(url.path, "");
  CHECK(split_http_url("http://192.0.2.1?a", url));
  CHECK_STR(url.path, "?a");
  for (const char* bad : {"https://a/", "http://", "http://:80/", "http://a:/", "http://a:0/", "http://a:65536/",
                          "http://a:8x/", "http://a:9999999999/", "http://[2001:db8::1]/"}) {
    CHECK(!split_http_url(bad, url));
  }
  CHECK(split_http_url(("http://" + std::string(63, 'a') + "/").c_str(), url));
  CHECK(!split_http_url(("http://" + std::string(64, 'a') + "/").c_str(), url));
}

const char* reject(const char* running, const char* offered, const char* project = "p", const char* board = "b") {
  static char text[LANOT_OTA_ERROR_SIZE];
  return reject_release({"p", running, "b"}, {project, offered, board}, text);
}

void test_releases() {
  // from old to new
  const char* const order[] = {"v0.2.5", "v0.2.5-1-g17f5219", "0.2.5-9-g17f5219-dirty", "v0.2.5-10-g1", "v0.2.10",
                               "v0.3.0", "v1.0.0-dirty", "v1.0.0-3-gabc", "v10.0.0"};
  const size_t count = sizeof order / sizeof order[0];
  for (size_t running = 0; running < count; ++running) {
    for (size_t offered = 0; offered < count; ++offered) {
      CHECK_EQ(reject(order[running], order[offered]) == nullptr, offered > running);
    }
  }
  // the same place in another branch, or with changes that were not committed
  CHECK(reject("v1.0.0-3-gabc", "v1.0.0-3-gdef") != nullptr);
  CHECK(reject("v1.0.0-3-gabc", "v1.0.0-3-gabc-dirty") != nullptr);
  CHECK_STR(reject("v1.0.0", "v2.0.0", "q", "c"), "the image is for another device");
  for (const char* version : {"v0.9.0", "v1.0.0", "v2.0.0", "abc"}) {
    CHECK_STR(reject("v1.0.0", version, "p", "c"), "the image is for another board: c, not b");
  }
  for (const char* bad : {"", "v", "17f5219", "v1", "v1.2", "v1.2.", "v1.2.3.4", "v1.2.3-", "v1.2.3-4", "v1.2.3-4-", "v1.2.3-4-g",
                          "v1.2.3-4-gxyz", "v1.2.3-rc1", "v0.2.4-mpy1.20-fix-3-g17f5219", "v1.2.3 ", "V1.2.3",
                          "v9999999999.0.0", "v1.2.3-dirty-dirty"}) {
    Release release;
    CHECK(!parse_release(bad, release));
    CHECK(reject(bad, "v99.0.0") != nullptr);
    CHECK(reject("v0.0.1", bad) != nullptr);
  }
}

// The record in the image, which is what the chips with TLS look at
void test_boards() {
  static_assert(board_record("nodemcu-32s").name[0] == 'n', "has to work in the compiler");
  const std::string longest(kMaxBoardName, 'a');
  CHECK_STR(board_record(longest.c_str()).name, longest);
  for (const std::string& bad : {std::string(), longest + "a", std::string("a b"), std::string("a\"b"), std::string("\xc3\xa6")}) {
    CHECK_EQ(board_record(bad.c_str()).name[0], '\0');
  }

  char text[LANOT_OTA_ERROR_SIZE];
  const BoardRecord running = board_record("nodemcu-32s");
  CHECK(reject_board(running, board_record("nodemcu-32s"), text) == nullptr);
  CHECK_STR(reject_board(running, board_record("other"), text), "the image is for another board: other, not nodemcu-32s");
  CHECK(reject_board(running, board_record("nodemcu-32"), text) != nullptr);
  CHECK(reject_board(running, board_record("nodemcu-32s2"), text) != nullptr);
  // Built before images had a record: other constants are in its place
  BoardRecord none;
  memset(&none, 'x', sizeof none);
  CHECK(reject_board(running, none, text) == nullptr);
  // Names that the build would not have made, the first without a zero at the end
  BoardRecord strange = running;
  memset(strange.name, 'y', sizeof strange.name);
  CHECK_STR(reject_board(board_record(longest.c_str()), strange, text),
            "the image is for another board: " + std::string(32, 'y') + ", not " + longest);
  strange.name[3] = '\n';
  CHECK(strstr(reject_board(running, strange, text), "yyy?yyy") != nullptr);
  strange.name[0] = '\0';
  CHECK_STR(reject_board(running, strange, text), "the image is for another board: , not nodemcu-32s");
}

void test_rules() {
  char project[32] = "lanot-nodetest";
  char full[32];
  memset(full, 'x', sizeof full);  // no zero at the end
  char version[32] = "v1.2";
  uint8_t hash[32] = {1};
  uint8_t other_hash[32] = {2};
  const ImageInfo running = {project, version, hash};
  CHECK(reject_image(running, {project, version, hash}) != nullptr);
  CHECK(reject_image(running, {project, version, other_hash}) == nullptr);  // the same version, built differently
  char older[32] = "v1.1";
  CHECK(reject_image(running, {project, older, other_hash}) == nullptr);
  CHECK(reject_image(running, {full, version, other_hash}) != nullptr);
  CHECK(reject_image({full, version, hash}, {full, version, other_hash}) == nullptr);

  char out[LANOT_OTA_VERSION_SIZE];
  copy_version(out, full);
  CHECK_STR(out, std::string(32, 'x'));
  copy_version(out, "v1\r\n\x7f\xff z");
  CHECK_STR(out, "v1?????z");
}

void test_commands() {
  static FakePlatform platform;
  static FakeHal hal;
  core_init(&platform, &hal);
  CHECK_EQ(lanot_ota_register(), LANOT_OK);
  Node root("Test");
  CHECK_EQ(start_module(root, "Ota", "bad", "prefix = x\nurl = http://example.com/a"), LANOT_ERR_INVALID_ARG);
  CHECK(root.first_child() == nullptr);
  CHECK_EQ(start_module(root, "Ota", "ota", "prefix = o\nurl = https://example.com/{target}"), LANOT_OK);
  CHECK_STR(g_source, "https://example.com/esp32");
  static Dispatcher dispatcher(root, platform);
  FrameParser parser;
  const auto run = [&](const std::string& datagram) { 
    return send_datagram(dispatcher, parser, datagram, Origin::kConsole);
  };
  // Not without a signature, and nothing else than starting needs one
  for (const char* command : {"ota\r\n", "os\r\n"}) {
    CHECK_STR(send_datagram(dispatcher, parser, command), "Refused: the device cannot read its key\r\n");
  }
  CHECK_STR(send_datagram(dispatcher, parser, "om\r\nop\r\noe\r\nov\r\n"), "idle\r\n0\r\nnone\r\nNone\r\n");

  CHECK_STR(run("ota\r\n"), "Update started\r\n");
  CHECK_STR(run("os\r\n"), "Update started\r\n");
  CHECK_EQ(g_starts, 2);
  // nothing from the network gets as far as the source
  CHECK_STR(run("ota\rurl=https://192.0.2.1/evil\n"), "Update started\r\n");
  CHECK_STR(run("os\rurl=https://192.0.2.1/evil\n"), "Update started\r\n");
  CHECK_STR(run("ota https://192.0.2.1/evil\r\n"), "");
  CHECK_EQ(g_starts, 4);
  CHECK_STR(g_source, "https://example.com/esp32");
  for (const lanot_ota_start_t result : {LANOT_OTA_NO_SOURCE, LANOT_OTA_BUSY, LANOT_OTA_ON_TRIAL, LANOT_OTA_TOO_SOON,
                                         LANOT_OTA_FAILED, LANOT_OTA_NO_KEY}) {
    g_result = result;
    const std::string answer = run("ota\r\n");
    CHECK(answer.size() > 2 && answer != "Update started\r\n");
  }

  CHECK_STR(run("om\r\nop\r\noe\r\nov\r\n"), "idle\r\n0\r\nnone\r\nNone\r\n");
  g_status.state = LANOT_OTA_DOWNLOADING;
  g_status.percent = 42;
  strcpy(g_status.version, "v2");
  strcpy(g_status.error, "wrong checksum");
  CHECK_STR(run("om\r\nop\r\noe\r\nov\r\n"), "downloading\r\n42\r\nwrong checksum\r\nv2\r\n");

  // The answers are what `bool` is everywhere else, and nobody has to sign the question
  CHECK_STR(send_datagram(dispatcher, parser, "ot\r\n"), "False\r\n");
  g_on_trial = true;
  CHECK_STR(send_datagram(dispatcher, parser, "ot\r\n"), "True\r\n");
  StringSink schema;
  write_extended_schema(dispatcher, schema);
  CHECK(schema.text.find(R"("url": "api/ota/trial", "command": "ot", "replies": true, "kind": "read", "type": "bool")") !=
        std::string::npos);
}

}  // namespace

int main() {
  test_source();
  test_http_source();
  test_releases();
  test_boards();
  test_rules();
  test_commands();
  return check::report();
}
