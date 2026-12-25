// Updates with a signed image over plain HTTP: prometheus_ota/signed_update.hpp with a server and a flash that misbehave.
// Argument: the folder that update_files.sh has made. Runs on the host with OpenSSL, and in lx106/ on the CPU of the
// ESP8266 with the mbedTLS of its SDK, where it also measures what the check takes.
#include "prometheus_ota/signed_update.hpp"

#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>

#include "check.hpp"
#include "prometheus_ota/http_head.hpp"

#ifdef LANOT_TEST_LX106
#include "../components/prometheus_ota/src/crypto_mbedtls2.hpp"
using TestCrypto = prometheus::ota::MbedtlsCrypto;
constexpr size_t kBitStep = 4999;  // each of these takes two signature checks
constexpr size_t kLengthStep = 997;
#else
#include "openssl_crypto.hpp"
using TestCrypto = prometheus::ota::OpenSsl;
constexpr size_t kBitStep = 1;
constexpr size_t kLengthStep = 13;
#endif

namespace {

using namespace prometheus::ota;

constexpr char kProject[] = "lanot-nodetest-esp8266";
constexpr char kVersion[] = "v1.2.3-4-g1234567";
constexpr char kBoard[] = "nodemcu-esp12e";
constexpr char kUrl[] = "http://updates.example:8000/{}/fw.ota.bin?x=1";  // not checked here, make_source_url() does

std::string load(const std::string& path) {
  FILE* file = fopen(path.c_str(), "rb");
  CHECK(file != nullptr);
  std::string data;
  char buffer[512];
  for (size_t count; file != nullptr && (count = fread(buffer, 1, sizeof buffer, file)) > 0;) data.append(buffer, count);
  if (file != nullptr) fclose(file);
  CHECK(!data.empty());
  return data;
}

struct Rig : Connection, Slot, UpdateEvents {
  // The server. The first request is for the trailer, the second for the file
  std::string file;
  std::string second_file;  // if not empty
  bool ranges = true;
  std::function<void(std::string&)> change;  // the whole answer
  size_t piece = 700;
  uint32_t pause = 0;  // seconds before each piece
  bool silent = false;
  bool refuses = false;
  int requests = 0;
  std::string request;
  std::string answer;
  size_t sent = 0;
  bool is_open = false;

  // The flash, with something else in it
  std::string flash = std::string(16 * 4096, 'x');
  int erased = 0;
  int written = 0;
  int fail_write = -1;
  bool corrupt_write = false;

  uint32_t now = 1000;
  std::string states;
  int percent = 0;
  std::string version;
  bool can_stop = true;
  int stops = 0;

  bool open(const char* host, uint16_t port) override {
    CHECK_STR(host, "updates.example");
    CHECK_EQ(port, uint16_t{8000});
    is_open = !refuses;
    request.clear();
    answer.clear();
    sent = 0;
    return is_open;
  }
  bool send(const char* data, size_t length) override {
    CHECK(is_open);
    request.append(data, length);
    if (request.size() > 4 && request.compare(request.size() - 4, 4, "\r\n\r\n") == 0) make_answer();
    return true;
  }
  void make_answer() {
    ++requests;
    CHECK_EQ(request.find("GET /{}/fw.ota.bin?x=1 HTTP/1.1\r\nHost: updates.example:8000\r\n"), size_t{0});
    const bool part = request.find("\r\nRange: bytes=-240\r\n") != std::string::npos;
    CHECK_EQ(part, requests == 1);
    const std::string& data = requests == 2 && !second_file.empty() ? second_file : file;
    if (part && ranges) {
      const size_t start = data.size() > kNamedTrailerSize ? data.size() - kNamedTrailerSize : 0;
      answer = "HTTP/1.1 206 Partial Content\r\ncontent-length: " + std::to_string(data.size() - start) +
               "\r\nContent-Range: bytes " + std::to_string(start) + "-" + std::to_string(data.size() - 1) + "/" +
               std::to_string(data.size()) + "\r\n\r\n" + data.substr(start);
    } else {
      answer = "HTTP/1.1 200 OK\r\nServer: test\r\nContent-Length: " + std::to_string(data.size()) + "\r\n\r\n" + data;
    }
    if (change) change(answer);
  }
  int receive(void* buffer, size_t size) override {
    CHECK(is_open && size > 0);
    now += pause;
    if (silent) return -1;
    size_t count = answer.size() - sent;
    if (count > size) count = size;
    if (count > piece) count = piece;
    memcpy(buffer, answer.data() + sent, count);
    sent += count;
    return static_cast<int>(count);
  }
  void close() override { is_open = false; }

  size_t size() override { return flash.size(); }
  bool erase_sector(size_t offset) override {
    CHECK(offset % 4096 == 0 && offset < flash.size());
    CHECK_EQ(stops, 1);
    ++erased;
    flash.replace(offset, 4096, 4096, '\xff');
    return true;
  }
  bool write(size_t offset, const void* data, size_t length) override {
    CHECK(offset % 4 == 0 && length % 4 == 0 && reinterpret_cast<uintptr_t>(data) % 4 == 0);
    CHECK(offset <= flash.size() && length <= flash.size() - offset);
    if (written++ == fail_write) return false;
    for (size_t i = 0; i < length; ++i) flash[offset + i] &= static_cast<const char*>(data)[i];  // as flash does
    if (corrupt_write && offset > 0) flash[offset + 5] ^= 1;
    return true;
  }
  bool read(size_t offset, void* buffer, size_t length) override {
    if (offset > flash.size() || length > flash.size() - offset) return false;
    memcpy(buffer, flash.data() + offset, length);
    return true;
  }

  uint32_t seconds() override { return now; }
  void state(lanot_ota_state_t state, int value) override {
    constexpr char kNames[] = "icdvr";
    if (states.empty() || states.back() != kNames[state]) states += kNames[state];
    CHECK(value >= 0 && value <= 100);
    percent = value;
  }
  void offered(const char* text) override { version = text; }
  bool before_writing() override {
    ++stops;
    return can_stop;
  }

  // The answer of the update, or "ok". Whatever happens, there is never anything to start that is not the whole file.
  std::string run(const PublicKeys& keys, const char* running = kVersion, const char* board = kBoard) {
    TestCrypto crypto;
    const std::unique_ptr<SignedUpdate> update(new SignedUpdate(*this, *this, crypto, *this, keys));
    const char* error = update->run(kUrl, {kProject, running, board});
    CHECK(!is_open);
    if (error == nullptr) {
      CHECK(flash.compare(0, file.size(), file) == 0);
      return "ok";
    }
    CHECK(strlen(error) < LANOT_OTA_ERROR_SIZE);
    CHECK(flash[0] != '\xe9');
    return error;
  }
};

struct Files {
  std::string folder;
  std::string newer = load(folder + "/newer.ota");
  PublicKeys key = PublicKeys::parse(load(folder + "/one.hex").c_str());
  std::string get(const char* name) const { return load(folder + "/" + name); }
};

std::string update(const std::string& file, const PublicKeys& keys, const std::function<void(Rig&)>& prepare = nullptr) {
  Rig rig;
  rig.file = file;
  if (prepare) prepare(rig);
  return rig.run(keys);
}

// Refused before the servers stop and before anything is erased.
std::string refused_early(const std::string& file, const PublicKeys& keys,
                          const std::function<void(Rig&)>& prepare = nullptr) {
  Rig rig;
  rig.file = file;
  if (prepare) prepare(rig);
  const std::string answer = rig.run(keys);
  CHECK_EQ(rig.stops, 0);
  CHECK_EQ(rig.erased + rig.written, 0);
  CHECK(answer != "ok");
  return answer;
}

void test_good(const Files& files) {
  for (const bool ranges : {true, false}) {
    for (const size_t piece : {size_t{1}, size_t{700}, size_t{100000}}) {
      Rig rig;
      rig.file = files.newer;
      rig.ranges = ranges;
      rig.piece = piece;
      CHECK_STR(rig.run(files.key), "ok");
      CHECK_STR(rig.states, "cdv");
      CHECK_EQ(rig.percent, 100);
      CHECK_STR(rig.version, "v1.2.3-5-gabcdef0");
      CHECK_EQ(rig.requests, 2);
      CHECK_EQ(rig.stops, 1);
      CHECK_EQ(rig.erased, static_cast<int>((files.newer.size() + 4095) / 4096));
    }
  }
  const std::string two = files.get("two.hex");
  CHECK_STR(update(files.newer, PublicKeys::parse((two + "," + files.get("one.hex")).c_str())), "ok");
  CHECK_STR(update(files.get("newest.ota"), files.key), "ok");
}

void test_which_image(const Files& files) {
  CHECK_STR(refused_early(files.newer, PublicKeys()), "there is no public key to check an image with");
  CHECK_STR(refused_early(files.newer, PublicKeys::parse("04")), "there is no public key to check an image with");
  CHECK_STR(refused_early(files.get("unsigned.ota"), files.key), "not signed");
  CHECK_STR(refused_early(files.get("newer.bin"), files.key), "the file is not packed for OTA, or cut off");
  CHECK_STR(refused_early(files.get("other_key.ota"), files.key), "signed with an unknown key");
  CHECK_STR(refused_early(files.get("older.ota"), files.key), "the image is older than the running one");
  CHECK_STR(refused_early(files.get("same.ota"), files.key), "already installed");
  CHECK_STR(refused_early(files.get("device.ota"), files.key), "the image is for another device");
  CHECK_STR(refused_early(files.get("chip.ota"), files.key), "unknown or broken trailer");
  CHECK_STR(refused_early(files.get("module.ota"), files.key), "unknown or broken trailer");

  Rig rig;
  rig.file = files.newer;
  CHECK_STR(rig.run(files.key, "17f5219"), "the running version has no order");
  CHECK_EQ(rig.erased, 0);

  // The trailer of a good image first, and then another one that is signed as well
  CHECK_EQ(files.get("older.ota").size(), files.newer.size());
  CHECK(files.get("newest.ota").size() != files.newer.size());
  for (const char* name : {"older.ota", "newest.ota"}) {
    const std::string other = files.get(name);
    CHECK_STR(update(files.newer, files.key, [&](Rig& r) { r.second_file = other; }), "the file has changed meanwhile");
  }
  // The same length and the good trailer, with the contents of another image
  std::string mixed = files.newer;
  mixed.replace(0, 3000, files.get("older.ota"), 0, 3000);
  CHECK_STR(update(files.newer, files.key, [&](Rig& r) { r.second_file = mixed; }), "wrong checksum");
}

// The pins of another board are other pins, and the device would keep the image because it still gets on the network.
void test_board(const Files& files) {
  const char kOther[] = "the image is for another board: lanot-pcb-rev-c, not nodemcu-esp12e";
  const std::string other = files.get("board.ota");
  // The first check: refused_early() looks that the servers run and nothing is written
  CHECK_STR(refused_early(other, files.key), kOther);
  CHECK_STR(refused_early(other, files.key, [](Rig& r) { r.ranges = false; }), kOther);
  // Not "already installed"
  CHECK_STR(refused_early(files.get("board_same.ota"), files.key), kOther);

  // On the other board it is the other way round
  Rig right;
  right.file = other;
  CHECK_STR(right.run(files.key, kVersion, "lanot-pcb-rev-c"), "ok");
  // Part of a name is another name
  for (const char* board : {"lanot-pcb-rev-c", "nodemcu-esp12", "nodemcu-esp12e2", "nodemcu-esp12E", ""}) {
    Rig rig;
    rig.file = files.newer;
    CHECK_STR(rig.run(files.key, kVersion, board), std::string("the image is for another board: nodemcu-esp12e, not ") + board);
    CHECK_EQ(rig.stops + rig.erased + rig.written, 0);
    CHECK_EQ(rig.requests, 1);
  }

  // The second check: the server swaps the file after the first request. It is as long as the good one, and signed too
  CHECK_EQ(other.size(), files.newer.size());
  CHECK_STR(update(files.newer, files.key, [&](Rig& r) { r.second_file = other; }), "the file has changed meanwhile");
  // The contents for the other board in front of the good trailer
  const size_t trailer = other.size() - kNamedTrailerSize;
  const std::string mixed = other.substr(0, trailer) + files.newer.substr(trailer);
  CHECK_STR(update(files.newer, files.key, [&](Rig& r) { r.second_file = mixed; }), "wrong checksum");

  // Another name in the trailer without signing it again
  const size_t name = trailer + kTrailerHeaderSize + 2 * kTrailerNameSize;
  CHECK_STR(std::string(other.c_str() + name), "lanot-pcb-rev-c");
  std::string renamed = other;
  renamed.replace(name, kTrailerNameSize, kBoard + std::string(kTrailerNameSize - strlen(kBoard), '\0'));
  CHECK_STR(refused_early(renamed, files.key), "wrong signature");

  // Signed, but not as the tool writes it
  for (const char* file : {"board_empty.ota", "board_32.ota", "board_space.ota", "version_2.ota"}) {
    CHECK_STR(refused_early(files.get(file), files.key), "unknown or broken trailer");
  }
  // The longest names, which have to fit in the answer
  const std::string own(kMaxBoardName, 'a');
  Rig names;
  names.file = files.get("board_31.ota");
  CHECK_STR(names.run(files.key, kVersion, own.c_str()),
            "the image is for another board: " + std::string(31, 'b') + ", not " + own);
}

void test_changed(const Files& files) {
  const std::string& good = files.newer;
  for (size_t bit = 0; bit < good.size() * 8; bit += kBitStep) {
    std::string changed = good;
    changed[bit / 8] = static_cast<char>(changed[bit / 8] ^ 1 << bit % 8);
    CHECK(update(changed, files.key) != "ok");
  }
  // Only the second time, in the trailer and in the image
  for (const size_t at : {size_t{0}, size_t{15}, size_t{16}, good.size() / 2, good.size() - kNamedTrailerSize - 1,
                          good.size() - kNamedTrailerSize,
                          good.size() - 80, good.size() - 1}) {
    std::string changed = good;
    changed[at] = static_cast<char>(changed[at] ^ 0x10);
    CHECK_STR(update(good, files.key, [&](Rig& r) { r.second_file = changed; }),
              at < good.size() - kNamedTrailerSize ? "wrong checksum" : "the file has changed meanwhile");
  }
  for (size_t length = 1; length < good.size(); length += kLengthStep) {
    refused_early(good.substr(0, length), files.key);
    refused_early(good.substr(0, length), files.key, [](Rig& r) { r.ranges = false; });
  }
  refused_early(good + std::string(16, '\0'), files.key);
  refused_early(std::string(16, '\0') + good, files.key);
  // Longer than the slot, whatever the end looks like
  CHECK_STR(refused_early(std::string(16 * 4096, '\0') + good, files.key), "the image does not fit");
}

void test_server(const Files& files) {
  const auto with = [&](const std::function<void(Rig&)>& prepare) { return update(files.newer, files.key, prepare); };
  const auto replace = [&](const char* from, const char* to, int request) {
    return with([=](Rig& r) {
      r.change = [=, &r](std::string& answer) {
        if (r.requests != request) return;
        const size_t at = answer.find(from);
        CHECK(at != std::string::npos);
        answer.replace(at, strlen(from), to);
      };
    });
  };
  CHECK_STR(with([](Rig& r) { r.refuses = true; }), "cannot connect to the server");
  CHECK_STR(with([](Rig& r) { r.silent = true; }), "the connection was lost");
  CHECK_STR(with([](Rig& r) { r.can_stop = false; }), "the servers did not stop");
  CHECK_STR(replace("206 Partial Content", "404 Not Found", 1), "the server answered with status 404");
  CHECK_STR(replace("200 OK", "503 Busy", 2), "the server answered with status 503");
  for (const char* status : {"301 Moved\r\nLocation: http://evil.example/", "302 Found", "307 Temporary", "308 P"}) {
    CHECK_STR(replace("206 Partial Content", status, 1), "the server redirects, which is not followed");
    CHECK_STR(replace("200 OK", status, 2), "the server redirects, which is not followed");
  }
  CHECK_STR(replace("Server: test", "Transfer-Encoding: chunked", 2), "the file has changed meanwhile");
  CHECK_STR(replace("Content-Length: ", "X: ", 2), "the file has changed meanwhile");
  CHECK_STR(replace("Content-Length: ", "Content-Length: 1", 2), "the file has changed meanwhile");
  CHECK_STR(replace("Content-Range: ", "X: ", 1), "the server gave an answer that makes no sense");
  CHECK_STR(replace("HTTP/1.1", "SSH-2.0", 1), "the server gave an answer that makes no sense");
  CHECK_STR(with([](Rig& r) {
    r.ranges = false;
    r.change = [](std::string& answer) { answer.replace(answer.find("Content-Length"), 7, "X-Conte"); };
  }), "the server does not tell the size of the image");
  // More than was said is not read
  CHECK_STR(with([](Rig& r) { r.change = [](std::string& answer) { answer += std::string(5000, 'z'); }; }),
            "the server gave an answer that makes no sense");
  // A head without an end
  CHECK_STR(with([](Rig& r) { r.change = [](std::string& a) { a = "HTTP/1.1 200 OK\r\nX: " + std::string(9000, 'y'); }; }),
            "the server gave an answer that makes no sense");
  // Cut off anywhere
  for (const int request : {1, 2}) {
    for (size_t length = 0; length < (request == 1 ? 322 : files.newer.size()); length += kLengthStep) {
      const std::string answer = with([=](Rig& r) {
        r.change = [=, &r](std::string& text) {
          if (r.requests == request) text.resize(length);
        };
      });
      CHECK_STR(answer, "the download was cut off");
    }
  }
  // A byte now and then: over after five minutes, and with the first request without having stopped anything
  Rig slow;
  slow.file = files.newer;
  slow.piece = 1;
  slow.pause = 9;
  CHECK_STR(slow.run(files.key), "the download took too long");
  CHECK_EQ(slow.stops, 0);
  CHECK(slow.now - 1000 <= SignedUpdate::kDeadlineSeconds + 10);
  Rig later;
  later.file = files.newer;
  later.change = [&](std::string&) {
    if (later.requests == 2) later.piece = 1, later.pause = 1;
  };
  CHECK_STR(later.run(files.key), "the download took too long");
  CHECK(later.now - 1000 <= SignedUpdate::kDeadlineSeconds + 10);
}

void test_flash(const Files& files) {
  for (int i = 0; i < static_cast<int>(files.newer.size() / 1024) + 2; ++i) {
    CHECK_STR(update(files.newer, files.key, [=](Rig& r) { r.fail_write = i; }), "cannot write to flash");
  }
  CHECK(update(files.newer, files.key, [](Rig& r) { r.corrupt_write = true; }) != "ok");
}

void test_head() {
  const auto parse = [](const std::string& text) {
    HttpHead head;
    for (size_t at = 0; at < text.size() && head.state() == HttpHead::State::kMore;) at += head.feed(&text[at], 1);
    return head;
  };
  const std::string ok = "HTTP/1.0 200 OK\n";
  CHECK(parse(ok + "CONTENT-LENGTH:12 \n\n").length == 12);
  CHECK(parse(ok + "Content-Length: 12\r\nContent-Length: 12\r\n\r\n").state() == HttpHead::State::kDone);
  CHECK(parse(ok + "X-Long: " + std::string(500, 'a') + "\r\nContent-Length: 7\r\n\r\n").length == 7);
  CHECK(parse(ok + "Content-Length: 12\r\n").state() == HttpHead::State::kMore);
  for (const char* bad : {"Content-Length: 12\nContent-Length: 13", "Content-Length: -1", "Content-Length:",
                          "Content-Length: 12, 12", "Content-Length: 9999999999", "Content-Range: bytes 0-9/*",
                          "Content-Range: bytes 9-0/10", "Content-Range: bytes 0-10/10", "Content-Range: items 0-9/10"}) {
    CHECK(parse(ok + bad + "\n\n").state() == HttpHead::State::kBad);
  }
  CHECK(parse(ok + "Content-Length: " + std::string(200, '0') + "\n\n").state() == HttpHead::State::kBad);
  for (const char* bad : {"HTTP/2 200\n", "HTTP/1.1 OK\n", "HTTP/1.1 20\n", "\n", "garbage\n"}) {
    CHECK(parse(bad).state() == HttpHead::State::kBad);
  }
  HttpHead head;
  const std::string text = ok + "\nbody";
  CHECK_EQ(head.feed(text.data(), text.size()), text.size() - 4);
}

#ifdef LANOT_TEST_LX106
// The stack is painted below the caller and looked at afterwards. This CPU has no register windows, so what is used here
// is what is used on the device.
extern "C" size_t test_heap_peak(void);
extern "C" void test_heap_reset(void);

__attribute__((noinline)) size_t stack_of(const std::function<void()>& work) {
  constexpr size_t kPainted = 32768;
  uint8_t* top = static_cast<uint8_t*>(__builtin_frame_address(0)) - 512;
  for (uint8_t* p = top - kPainted; p < top; ++p) *const_cast<volatile uint8_t*>(p) = 0xA5;
  work();
  const uint8_t* used = top - kPainted;
  while (used < top && *used == 0xA5) ++used;
  return static_cast<size_t>(static_cast<uint8_t*>(__builtin_frame_address(0)) - used);
}

void measure(const Files& files) {
  Rig rig;
  rig.file = files.newer;
  TestCrypto crypto;
  const std::unique_ptr<SignedUpdate> update(new SignedUpdate(rig, rig, crypto, rig, files.key));
  const char* error = "not run";
  test_heap_reset();
  const size_t stack = stack_of([&] { error = update->run(kUrl, {kProject, kVersion, kBoard}); });
  CHECK(error == nullptr);
  const size_t heap = test_heap_peak();
  uint8_t digest[kDigestSize] = {1};
  uint8_t signature[kP256SignatureSize];
  memset(signature, 1, sizeof signature);  // possible, but wrong
  uint8_t point[kP256KeySize];
  memcpy(point, files.key[0], sizeof point);
  bool right = true;
  const size_t alone = stack_of([&] { right = crypto.verify_p256(point, digest, signature); });
  CHECK(!right);
  printf("a signature check on its own: %u bytes of stack\n", static_cast<unsigned>(alone));
  printf("a whole update: %u bytes of stack, %u of heap in the signature check, %u for the update itself\n",
         static_cast<unsigned>(stack), static_cast<unsigned>(heap), static_cast<unsigned>(sizeof(SignedUpdate)));
  // LANOT_OTA_STACK in prometheus_ota/CMakeLists.txt is chosen for these. The sockets and NVS come on top, not below
  CHECK(stack <= 3584);
  CHECK(heap <= 5120);
}
#endif

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  Files files{argv[1]};
#ifdef LANOT_TEST_LX106
  measure(files);
#endif
  test_head();
  test_good(files);
  test_which_image(files);
  test_board(files);
  test_changed(files);
  test_server(files);
  test_flash(files);
  return check::report();
}
