// The servers over real sockets: split, malformed, oversized and slow input, and limits. What they answer
// to well-behaved clients is compared with the Python version in golden_test --sockets.
#include <sys/resource.h>

#include <cstring>
#include <map>
#include <memory>
#include <random>
#include <thread>

#include "fakes.hpp"
#include "prometheus/schema.hpp"
#include "server_rig.hpp"

using namespace prometheus;

namespace {

FakePlatform platform;
FakeHal hal;

lanot_err_t echo(lanot_node_t*, const lanot_args_t* args, lanot_reply_t* reply) {
  lanot_reply_str(reply, lanot_args_str(args, "x"));
  return LANOT_OK;
}

lanot_err_t huge(lanot_node_t*, const lanot_args_t*, lanot_reply_t* reply) {
  lanot_reply_str(reply, std::string(kMaxReply, 'h').c_str());
  return LANOT_OK;
}

int g_silent_calls = 0;
lanot_err_t silent(lanot_node_t*, const lanot_args_t*, lanot_reply_t*) {
  ++g_silent_calls;
  return LANOT_OK;
}

const lanot_command_t kRoot[] = {
    {"echo", "e", true, LANOT_OPEN, echo, LANOT_READ, LANOT_TYPE_STRING, nullptr, nullptr},
    {"huge", "h", true, LANOT_OPEN, huge, LANOT_READ, LANOT_TYPE_STRING, nullptr, nullptr},
    {"silent", "s", false, LANOT_OPEN, silent, LANOT_ACTION, LANOT_TYPE_NONE, nullptr, nullptr},
    LANOT_COMMAND_END};

struct Rig {
  explicit Rig(const ServerOptions& options = loopback_options())
      : root("Rig", kRoot), dispatcher(root, platform), server(dispatcher, root, options) {
    CHECK(server.start());
  }
  ~Rig() { CHECK_EQ(platform.locked, 0); }

  Node root;
  Dispatcher dispatcher;
  NetworkServer server;
};

const std::string kVersion = "1.2.3/4.5.6\r\n";

std::string status_of(const std::string& response) { return http_result(response).substr(0, 4); }

void test_udp() {
  Rig rig;
  TestClient a(SOCK_DGRAM, rig.server.udp_port());
  TestClient b(SOCK_DGRAM, rig.server.udp_port());

  // each answer is a datagram of its own
  a.send("version\r\ne\rx=1\ns\r\ne\rx=2\n");
  pump(rig.server);
  CHECK_STR(a.read(), kVersion);
  CHECK_STR(a.read(), "1\r\n");
  CHECK_STR(a.read(), "2\r\n");
  CHECK_STR(a.read(), "");

  // frames split over datagrams, from two clients at the same time
  CHECK_STR(exchange(rig.server, a, "ver"), "");
  CHECK_STR(exchange(rig.server, b, "e\rx="), "");
  CHECK_STR(exchange(rig.server, a, "sion\r\n"), kVersion);
  CHECK_STR(exchange(rig.server, b, "b\n"), "b\r\n");

  // rubbish does not get an answer, and does not stop the server
  CHECK_STR(exchange(rig.server, a, std::string("\0\r\n\xff\xfe\r\n\r\r\r\n\n\n", 12)), "");
  CHECK_STR(exchange(rig.server, a, ""), "");
  std::string many = "e\rx=1";
  for (size_t i = 0; i < kMaxArgs; ++i) many += "&a" + std::to_string(i);
  CHECK_STR(exchange(rig.server, a, many + "\nversion\r\n"), kVersion);
  CHECK_STR(exchange(rig.server, a, std::string(kMaxFrame + 1, 'x') + "\r\nversion\r\n"), kVersion);

  // an answer that does not fit is not cut off but left out
  const size_t logged = platform.logged.size();
  CHECK_STR(exchange(rig.server, a, "h\r\nversion\r\n"), kVersion);
  CHECK_EQ(platform.logged.size(), logged + 1);

  // the largest datagram works; a larger one is dropped as a whole, not cut off
  const std::string padding(kMaxDatagram - 9, '\n');
  CHECK_STR(exchange(rig.server, a, padding + "version\r\n"), kVersion);
  CHECK_STR(exchange(rig.server, a, "version\r\n\n" + padding), "");
  CHECK_STR(exchange(rig.server, a, "version\r\n"), kVersion);

  // a burst is handled over several rounds
  for (int i = 0; i < 20; ++i) a.send("e\rx=" + std::to_string(i) + "\n");
  pump(rig.server);
  std::string all;
  for (int i = 0; i < 20; ++i) all += std::to_string(i) + "\r\n";
  CHECK_STR(a.read_all(), all);
}

void test_udp_peers() {
  ServerOptions options = loopback_options();
  options.udp_fragment_timeout = 300;
  Rig rig(options);

  // the client heard from least recently is forgotten first
  std::vector<std::unique_ptr<TestClient>> clients;
  for (size_t i = 0; i < kUdpPeers + 1; ++i) {
    clients.push_back(std::make_unique<TestClient>(SOCK_DGRAM, rig.server.udp_port()));
    CHECK_STR(exchange(rig.server, *clients[i], "ver"), "");
    usleep(2000);
  }
  CHECK_STR(exchange(rig.server, *clients.back(), "sion\r\n"), kVersion);
  CHECK_STR(exchange(rig.server, *clients[1], "sion\r\n"), kVersion);
  CHECK_STR(exchange(rig.server, *clients[0], "sion\r\n"), "");

  // half a command from long ago does not spoil the next one
  CHECK_STR(exchange(rig.server, *clients[0], "ver"), "");
  usleep(350000);
  CHECK_STR(exchange(rig.server, *clients[0], "version\r\n"), kVersion);
}

void test_tcp() {
  Rig rig;
  TestClient client(SOCK_STREAM, rig.server.tcp_port());
  TestClient other(SOCK_STREAM, rig.server.tcp_port());

  // one byte at a time; the command runs once, after the \r
  std::string all;
  for (const char c : std::string("version\r\n\nversion\r\n")) all += exchange(rig.server, client, std::string(1, c));
  CHECK_STR(all, kVersion + kVersion);

  // arguments that arrive later are waited for, while others are served
  CHECK_STR(exchange(rig.server, client, "e\rx=lat"), "");
  CHECK_STR(exchange(rig.server, other, "version\r\n"), kVersion);
  CHECK_STR(exchange(rig.server, client, "er\n"), "later\r\n");

  // wherever the reads of the server happen to split the input, \r at the end of one included
  for (int padding = 0; padding < 300; ++padding) {
    CHECK_STR(exchange(rig.server, client, std::string(static_cast<size_t>(padding), '\n') + "e\rx=1\n"), "1\r\n");
  }

  CHECK_STR(exchange(rig.server, client, std::string("\0\xff\r\n\0\0\0\n", 8) + "version\r\n"), kVersion);
  CHECK_STR(exchange(rig.server, client, std::string(5000, 'x') + "\r\nversion\r\n"), kVersion);
  CHECK_STR(exchange(rig.server, client, "h\r\nversion\r\n"), kVersion);
  CHECK(!client.closed());

  // `quit` closes after the answers before it
  CHECK_STR(exchange(rig.server, client, "version\r\nquit\r\n"), kVersion);
  CHECK(client.closed());
  CHECK(!client.was_reset());

  // printf 'version\r\n' | nc -N
  other.send("version\r\n");
  other.half_close();
  pump(rig.server);
  CHECK_STR(other.read_all(), kVersion);
  CHECK(other.closed());
}

void test_tcp_limits() {
  ServerOptions options = loopback_options();
  options.tcp_idle = 400;
  options.tcp_send_timeout = 100;
  Rig rig(options);
  std::vector<std::unique_ptr<TestClient>> clients;
  const auto connect = [&]() -> TestClient& {
    clients.push_back(std::make_unique<TestClient>(SOCK_STREAM, rig.server.tcp_port()));
    return *clients.back();
  };
  for (size_t i = 0; i < kTcpClients; ++i) CHECK_STR(exchange(rig.server, connect(), "version\r\n"), kVersion);

  // full, and everyone is active: the new one is turned away
  TestClient& extra = connect();
  pump(rig.server);
  extra.read_all();
  CHECK(extra.closed());
  for (size_t i = 0; i < kTcpClients; ++i) CHECK_STR(exchange(rig.server, *clients[i], "version\r\n"), kVersion);

  // silent clients keep their connection, as long as nobody needs the place
  pump_for(rig.server, 450);
  CHECK_STR(exchange(rig.server, *clients[0], "version\r\n"), kVersion);
  usleep(2000);
  CHECK_STR(exchange(rig.server, *clients[2], "version\r\n"), kVersion);
  CHECK_STR(exchange(rig.server, connect(), "version\r\n"), kVersion);
  clients[1]->read_all();
  CHECK(clients[1]->closed());
  CHECK_STR(exchange(rig.server, *clients[0], "version\r\n"), kVersion);

  // a client that leaves makes room
  clients[0]->close();
  pump(rig.server);
  CHECK_STR(exchange(rig.server, connect(), "version\r\n"), kVersion);
}

void test_tcp_slow_reader() {
  ServerOptions options = loopback_options();
  options.tcp_send_timeout = 1500;
  Rig rig(options);
  TestClient slow(SOCK_STREAM, rig.server.tcp_port(), 65536);
  TestClient other(SOCK_STREAM, rig.server.tcp_port());
  const std::string command = "e\rx=" + std::string(400, 'v') + "\n";

  // asks without reading until the server stops taking more
  size_t asked = 0;
  size_t partial = 0;
  for (int idle = 0; idle < 3;) {
    const size_t sent = slow.send(command.substr(partial));
    partial = (partial + sent) % command.size();
    asked += sent;
    idle = sent == 0 ? idle + 1 : 0;
    pump(rig.server, 3);
  }
  CHECK(asked > 100000);
  CHECK_STR(exchange(rig.server, other, "version\r\n"), kVersion);

  // nothing is lost once it does read
  std::string all;
  const size_t frames = asked / command.size();
  const int64_t end = test_ms() + 20000;
  while (all.size() < frames * 402 && test_ms() < end) {
    CHECK(rig.server.run_once(1));
    all += slow.read_all();
  }
  CHECK_EQ(all.size(), frames * 402);
  std::string expected;
  for (size_t i = 0; i < frames; ++i) expected += std::string(400, 'v') + "\r\n";
  CHECK(all == expected);

  // one that never reads is dropped
  TestClient stuck(SOCK_STREAM, rig.server.tcp_port(), 2048);
  for (int idle = 0; idle < 3;) {
    idle = stuck.send(command) == 0 ? idle + 1 : 0;
    pump(rig.server, 3);
  }
  pump_for(rig.server, 1700);
  stuck.read_all();
  CHECK(stuck.closed());
  CHECK_STR(exchange(rig.server, other, "version\r\n"), kVersion);
}

// "done target rest", or the error status
std::string parse(const std::string& input, size_t step = 0) {
  static HttpRequest request;
  request.reset();
  size_t used = 0;
  while (used < input.size() && request.state() != HttpRequest::State::kDone &&
         request.state() != HttpRequest::State::kError) {
    used += request.consume(input.data() + used, step == 0 ? input.size() - used : std::min(step, input.size() - used));
  }
  if (request.state() == HttpRequest::State::kError) return std::to_string(request.error());
  if (request.state() != HttpRequest::State::kDone) return request.between_headers() ? "between" : "more";
  return std::string(request.is_head() ? "head" : "done") + " " + std::string(request.target(), request.target_length()) + " " + input.substr(used);
}

void test_http_parser() {
  const std::string simple = "GET /a?b=c HTTP/1.1\r\nHost: x\r\nA: b\r\n\r\nrest";
  CHECK_STR(parse(simple), "done a?b=c rest");
  for (size_t step = 1; step < 20; ++step) CHECK_STR(parse(simple, step), "done a?b=c rest");
  CHECK_STR(parse("GET / HTTP/1.0\n\n"), "done  ");
  CHECK_STR(parse("\r\n\r\nGET / HTTP/1.0\r\n\r\n"), "done  ");
  CHECK_STR(parse(""), "more");
  CHECK_STR(parse("GET / HTTP/1.0"), "more");
  CHECK_STR(parse("GET / HTTP/1.0\r\n"), "between");
  CHECK_STR(parse("GET / HTTP/1.0\r\nHost: x"), "more");
  CHECK_STR(parse("GET / HTTP/1.0\r\nHost: x\r\n"), "between");

  for (const char* line : {"GET", "GET ", "GET /", "GET / ", " / HTTP/1.1", "GET  / HTTP/1.1", "GET / HTTP/1.1 ",
                           "GET x HTTP/1.1", "GET http://x/ HTTP/1.1", "GET / HTTX/1.1", "GET / HTTP/11", "\x16\x03\x01"}) {
    CHECK_STR(parse(std::string(line) + "\r\n\r\n"), "400");
  }
  CHECK_STR(parse("POST / HTTP/1.1\r\n\r\n"), "405");
  CHECK_STR(parse("HEAD /a HTTP/1.1\r\n\r\n"), "head a ");
  CHECK_STR(parse("HEADS / HTTP/1.1\r\n\r\n"), "405");
  CHECK_STR(parse("head / HTTP/1.1\r\n\r\n"), "405");
  CHECK_STR(parse("GETS / HTTP/1.1\r\n\r\n"), "405");
  CHECK_STR(parse("GET / HTTP/2.0\r\n\r\n"), "505");

  // the limits, to the byte
  const std::string longest(kMaxRequestLine - strlen("GET / HTTP/1.1\r"), 'p');
  CHECK_STR(parse("GET /" + longest + " HTTP/1.1\r\n\r\n"), "done " + longest + " ");
  CHECK_STR(parse("GET /" + longest + "p HTTP/1.1\r\n\r\n"), "414");
  const std::string headers(kMaxRequestHeaders - 4, 'h');
  CHECK_STR(parse("GET / HTTP/1.1\r\n:" + headers + "\r\n\r\n"), "431");
  CHECK_STR(parse("GET / HTTP/1.1\r\n" + headers + "\r\n\r\n"), "done  ");
}

void test_http_condition() {
  const auto condition = [](const std::string& headers) {
    HttpRequest request;
    const std::string input = "GET / HTTP/1.1\r\n" + headers + "\r\n";
    CHECK_EQ(request.consume(input.data(), input.size()), input.size());
    CHECK(request.state() == HttpRequest::State::kDone);
    return std::string(request.condition());
  };
  CHECK_STR(condition(""), "");
  CHECK_STR(condition("Host: x\r\nAccept: */*\r\n"), "");
  CHECK_STR(condition("Host: x\r\nIf-None-Match: \"a\"\r\nAccept: */*\r\n"), "If-None-Match: \"a\"");
  CHECK_STR(condition("if-none-match:W/\"a\"\r\n"), "if-none-match:W/\"a\"");
  CHECK_STR(condition("If-None-Match: 1\r\nIf-None-Match: 2\r\n"), "If-None-Match: 1");
  CHECK_STR(condition("If-None-Match\r\nX-If-None-Match: 1\r\nIf-Match: 1\r\n"), "");
  CHECK_STR(condition("A: " + std::string(100, 'a') + "\r\nIf-None-Match: " + std::string(100, 'b') + "\r\n"),
            "If-None-Match: " + std::string(47 - 15, 'b'));
}

void test_http() {
  ServerOptions options = loopback_options();
  options.http_request_timeout = 400;
  options.http_header_pause = 100;
  Rig rig(options);
  NetworkServer& server = rig.server;

  // one byte at a time, one answer
  {
    TestClient client(SOCK_STREAM, server.http_port());
    std::string response;
    for (const char c : std::string("GET /version HTTP/1.1\r\nHost: x\r\n\r\n")) {
      client.send(std::string(1, c));
      CHECK(server.run_once(0));
      response += client.read_all();
    }
    pump(server);
    response += client.read_all();
    CHECK_STR(http_result(response), "200 {\"value\": \"1.2.3/4.5.6\"}");
    CHECK(client.closed());
    CHECK(!client.was_reset());
  }

  // the head and a short body fit in the recv(200) of the generated clients, and come in one piece
  {
    TestClient client(SOCK_STREAM, server.http_port());
    client.send("GET /version HTTP/1.1\r\nHost: x\r\n");
    pump(server);
    CHECK_STR(client.read(), "");
    pump_for(server, 150);
    CHECK_STR(http_result(client.read(200)), "200 {\"value\": \"1.2.3/4.5.6\"}");
  }

  // printf 'GET /version HTTP/1.0\r\n' | nc -N
  {
    TestClient client(SOCK_STREAM, server.http_port());
    client.send("GET /version HTTP/1.0\r\n");
    client.half_close();
    pump(server);
    CHECK_STR(status_of(client.read_all()), "200 ");
    CHECK(client.closed());
  }

  // a command runs once, and answers null if it has nothing to say
  g_silent_calls = 0;
  CHECK_STR(http_result(http_get(server, "api/silent")), "200 {\"value\": null}");
  CHECK_EQ(g_silent_calls, 1);
  CHECK_STR(http_result(http_get(server, "h")), "500 ");
  CHECK_STR(http_result(http_get(server, "nosuch")), "404 ");
  CHECK_STR(http_result(http_get(server, "")), "404 ");
  CHECK_STR(http_result(http_get(server, "version?callback=alert(1)")), "400 ");
  CHECK_STR(http_result(http_get(server, "e?" + std::string(kMaxFrame + 1, 'x'))), "400 ");
  CHECK_STR(http_result(http_request(server, "rubbish\r\n\r\n")), "400 ");
  const std::string post = http_request(server, "POST /version HTTP/1.1\r\nContent-Length: 3\r\n\r\nabc");
  CHECK_STR(http_result(post), "405 ");
  CHECK(post.find("\r\nAllow: GET\r\n") != std::string::npos);

  // refused before everything has been read: the client still gets the answer, not a reset
  CHECK_STR(http_result(http_request(server, "GET /" + std::string(60000, 'x'))), "414 ");
  CHECK_STR(http_result(http_request(server, "GET / HTTP/1.1\r\nA: " + std::string(60000, 'x'))), "431 ");
  // a second request on the connection is not answered
  CHECK_STR(http_result(http_request(server, "GET /version HTTP/1.1\r\n\r\nGET /version HTTP/1.1\r\n\r\n")),
            "200 {\"value\": \"1.2.3/4.5.6\"}");

  // too slow
  CHECK_STR(http_result(http_request(server, "GET /vers")), "408 ");
  CHECK_STR(http_result(http_request(server, "GET /version HTTP/1.1\r\nHos")), "408 ");
  CHECK_STR(http_request(server, ""), "");  // connected and said nothing
  {
    // trickling in does not help
    TestClient client(SOCK_STREAM, server.http_port());
    client.send("GET /version HTTP/1.1\r\n");
    std::string response;
    const int64_t begin = test_ms();
    while (response.empty() && test_ms() - begin < 2000) {
      client.send("a");
      pump_for(server, 10);
      response = client.read_all();
    }
    CHECK(test_ms() - begin < 1500);
    CHECK_STR(http_result(response), "408 ");
  }

  // a client that disappears in the middle
  {
    TestClient client(SOCK_STREAM, server.http_port());
    client.send("GET /ver");
    pump(server);
  }
  pump(server);
  CHECK_STR(status_of(http_get(server, "version")), "200 ");
}

void test_http_limits() {
  ServerOptions options = loopback_options();
  options.http_request_timeout = 800;
  Rig rig(options);
  std::vector<std::unique_ptr<TestClient>> clients;
  for (size_t i = 0; i < kHttpClients + 2; ++i) {
    clients.push_back(std::make_unique<TestClient>(SOCK_STREAM, rig.server.http_port()));
    clients.back()->send(i < kHttpClients ? "GET /ver" : "GET /version HTTP/1.1\r\n\r\n");
  }
  // the places are taken by slow clients; the last two wait, and do not keep the loop busy
  pump(rig.server);
  CHECK_STR(clients.back()->read_all(), "");
  int rounds = 0;
  for (const int64_t end = test_ms() + 100; test_ms() < end; ++rounds) CHECK(rig.server.run_once(20));
  CHECK(rounds < 20);
  // UDP and TCP are not affected
  TestClient udp(SOCK_DGRAM, rig.server.udp_port());
  CHECK_STR(exchange(rig.server, udp, "version\r\n"), kVersion);

  // finishing one makes room for the next
  CHECK_STR(status_of(exchange(rig.server, *clients[0], "sion HTTP/1.1\r\n\r\n")), "200 ");
  pump(rig.server);
  CHECK_STR(status_of(clients[kHttpClients]->read_all()), "200 ");
  CHECK_STR(status_of(clients[kHttpClients + 1]->read_all()), "200 ");

  // the slow ones run into the timeout, and connections that only wait to be closed give up their place
  pump_for(rig.server, 850);
  for (size_t i = 1; i < kHttpClients; ++i) CHECK_STR(status_of(clients[i]->read_all()), "408 ");
  for (size_t i = 0; i < kHttpClients; ++i) {
    clients.push_back(std::make_unique<TestClient>(SOCK_STREAM, rig.server.http_port()));
    CHECK_STR(status_of(exchange(rig.server, *clients.back(), "GET /version HTTP/1.1\r\n\r\n")), "200 ");
  }
}

using Clients = std::vector<std::unique_ptr<TestClient>>;

TestClient& connect_from(Clients& clients, uint32_t host, uint16_t port) {
  clients.push_back(std::make_unique<TestClient>(SOCK_STREAM, port, 0, host));
  return *clients.back();
}

void test_tcp_per_address() {
  ServerOptions options = loopback_options();
  options.tcp_per_address = 2;
  options.tcp_idle = 300;
  Rig rig(options);
  const uint16_t port = rig.server.tcp_port();
  Clients clients;
  CHECK_STR(exchange(rig.server, connect_from(clients, 2, port), "version\r\n"), kVersion);
  usleep(2000);
  CHECK_STR(exchange(rig.server, connect_from(clients, 2, port), "version\r\n"), kVersion);

  // the third is turned away although there is a place, which another address then gets
  TestClient& third = connect_from(clients, 2, port);
  pump(rig.server);
  third.read_all();
  CHECK(third.closed());
  CHECK_STR(exchange(rig.server, connect_from(clients, 3, port), "version\r\n"), kVersion);

  // after a while a new one takes the place of an old one from the same address, and not of anyone else
  pump_for(rig.server, 350);
  CHECK_STR(exchange(rig.server, *clients[1], "version\r\n"), kVersion);
  CHECK_STR(exchange(rig.server, connect_from(clients, 2, port), "version\r\n"), kVersion);
  clients[0]->read_all();
  CHECK(clients[0]->closed());
  CHECK_STR(exchange(rig.server, *clients[1], "version\r\n"), kVersion);
  CHECK_STR(exchange(rig.server, *clients[3], "version\r\n"), kVersion);
}

const std::string kGetVersion = "GET /version HTTP/1.1\r\n\r\n";

void test_http_per_address() {
  ServerOptions options = loopback_options();
  options.http_per_address = 2;
  options.http_waiting_per_address = 4;
  options.http_request_timeout = 400;
  Rig rig(options);
  const uint16_t port = rig.server.http_port();

  // one host opens what it can and sends nothing
  Clients slow;
  for (int i = 0; i < 7; ++i) {
    connect_from(slow, 2, port);
    pump(rig.server);  // connect() waits when the queue of the socket is full
  }
  for (int i = 0; i < 7; ++i) slow[static_cast<size_t>(i)]->read_all();
  for (size_t i = 0; i < 6; ++i) CHECK(!slow[i]->closed());
  CHECK(slow[6]->closed());

  // another one is still served at once, again and again
  Clients others;
  for (int i = 0; i < 5; ++i) {
    CHECK_STR(status_of(exchange(rig.server, connect_from(others, 3, port), kGetVersion)), "200 ");
  }

  // the waiting ones get their turn when the first two run out of time
  slow[2]->send(kGetVersion);
  slow[5]->send(kGetVersion);
  pump(rig.server);
  CHECK_STR(slow[2]->read_all(), "");
  pump_for(rig.server, 450);
  CHECK_STR(status_of(slow[2]->read_all()), "200 ");
  pump_for(rig.server, 450);
  CHECK_STR(status_of(slow[5]->read_all()), "200 ");

  // what a browser does: six connections with a request each, all of them answered
  slow.clear();
  pump(rig.server);
  Clients browser;
  for (int i = 0; i < 6; ++i) {
    connect_from(browser, 4, port).send("GET /version HTTP/1.1\r\n");
    CHECK(rig.server.run_once(0));
  }
  for (const auto& client : browser) client->send("\r\n");
  pump(rig.server);
  for (const auto& client : browser) CHECK_STR(status_of(client->read_all()), "200 ");
}

void test_http_waiting_timeout() {
  ServerOptions options = loopback_options();
  options.http_per_address = 1;
  options.http_wait_timeout = 100;
  Rig rig(options);
  Clients clients;
  connect_from(clients, 2, rig.server.http_port());
  connect_from(clients, 2, rig.server.http_port());
  pump(rig.server);
  int rounds = 0;
  for (const int64_t end = test_ms() + 150; test_ms() < end; ++rounds) CHECK(rig.server.run_once(50));
  CHECK(rounds < 20);
  clients[1]->read_all();
  CHECK(clients[1]->closed());
  clients[0]->read_all();
  CHECK(!clients[0]->closed());
  // stop() closes the ones that wait as well
  connect_from(clients, 2, rig.server.http_port());
  pump(rig.server);
  rig.server.stop();
  clients[2]->read_all();
  CHECK(clients[2]->closed());
}

void test_rate_limiter() {
  RateLimiter limiter(10, 3);
  bool first = false;
  uint32_t now = UINT32_MAX - 150;  // wraps around on the way
  for (int i = 0; i < 3; ++i) CHECK(limiter.allow(1, now, &first) && !first);
  CHECK(!limiter.allow(1, now, &first) && first);
  CHECK(!limiter.allow(1, now, &first) && !first);
  CHECK(limiter.allow(2, now, &first));
  CHECK(!limiter.allow(1, now += 99, &first));
  CHECK(limiter.allow(1, now += 1, &first));
  CHECK(!limiter.allow(1, now, &first) && first);
  // it does not save up more than the burst
  now += 100000;
  for (int i = 0; i < 3; ++i) CHECK(limiter.allow(1, now, &first));
  CHECK(!limiter.allow(1, now, &first));
  // one more address than there are places: the oldest one is forgotten
  for (uint32_t i = 0; i < kClientAddresses; ++i) CHECK(limiter.allow(100 + i, now + 1, &first));
  CHECK(limiter.allow(1, now + 1, &first));

  RateLimiter off(0, 0);
  for (int i = 0; i < 1000; ++i) CHECK(off.allow(1, 0, &first));
}

void test_attempts() {
  ServerOptions options = loopback_options();
  options.attempts_per_second = 20;
  options.attempts_burst = 5;
  Rig rig(options);
  const size_t logged = platform.logged.size();
  TestClient noisy(SOCK_DGRAM, rig.server.udp_port(), 0, 2);
  for (int i = 0; i < 50; ++i) noisy.send("e\rx=1\n");
  pump(rig.server);
  const size_t answers = noisy.read_all().size() / 3;
  CHECK(answers >= 5 && answers <= 8);
  CHECK_EQ(platform.logged.size(), logged + 1);

  // the same budget for connections, and none of it is taken from others
  Clients clients;
  TestClient& refused = connect_from(clients, 2, rig.server.tcp_port());
  pump(rig.server);
  refused.read_all();
  CHECK(refused.closed());
  TestClient& other = connect_from(clients, 3, rig.server.tcp_port());
  // commands on an open connection are not counted
  for (int i = 0; i < 20; ++i) CHECK_STR(exchange(rig.server, other, "version\r\n"), kVersion);

  usleep(120000);
  CHECK_STR(exchange(rig.server, noisy, "version\r\n"), kVersion);
}

// The answers of the Python version with #34, run on CPython 3.13; until that is merged it stops on these, so they are
// not in the golden files.
void test_invalid_utf8() {
  Rig rig;
  TestClient udp(SOCK_DGRAM, rig.server.udp_port());
  TestClient tcp(SOCK_STREAM, rig.server.tcp_port());
  const std::vector<std::pair<std::string, std::string>> cases = {
      {"e\rx=\xff\nversion\r\n", kVersion},          // one bad frame, and the next one still runs
      {"e\rx=\xc3\nversion\r\n", kVersion},          // cut off
      {"e\rx=1&\xff\nversion\r\n", kVersion},        // in an argument the command does not know
      {"e\r\xff=1&x=1\nversion\r\n", kVersion},
      {"e\xff\rx=1\nversion\r\n", kVersion},         // in the command
      {"e\rx=\xc0\x80\nversion\r\n", kVersion},      // overlong
      {"e\rx=\xed\xa0\x80\nversion\r\n", kVersion},  // a surrogate
      {"e\rx=\xf4\x90\x80\x80\nversion\r\n", kVersion},
      {"e\rx=\xc3\xa6 \xe2\x82\xac \xf0\x9f\x98\x80\n", "\xc3\xa6 \xe2\x82\xac \xf0\x9f\x98\x80\r\n"},
  };
  for (const auto& item : cases) {
    CHECK_EQ(udp.send(item.first), item.first.size());
    pump(rig.server);
    CHECK_STR(udp.read_all(), item.second);
    CHECK_STR(exchange(rig.server, tcp, item.first), item.second);
  }
}

void add_leds(Node& root, int count) {
  for (int i = 0; i < count; ++i) {
    const std::string number = std::to_string(i);
    CHECK_EQ(start_module(root, "Led", "a_rather_long_led_" + number, "prefix = l" + number + "_\npin = gpio1"),
             LANOT_OK);
  }
}

// The builtin modules never give their nodes back, so the trees for schemas share one.
void test_schemas() {
  ServerOptions options = loopback_options();
  options.http_response_timeout = 5000;
  Rig rig(options);
  add_leds(rig.root, 28);
  JsonApi api(rig.dispatcher);

  std::map<std::string, std::string> expected;
  StringSink extended;
  write_extended_schema(rig.dispatcher, extended);
  expected["schema/v2"] = extended.text;
  for (const std::string target : {"schema", "schemauri", "schema?callback=cb"}) {
    StringSink sink;
    CHECK(api.handle(target.data(), target.size(), sink) == HttpStatus::kOk);
    expected[target] = sink.text;
  }
  CHECK(extended.text.size() > 5 * kMaxReply);
  CHECK(expected["schema"].size() > 2 * kMaxReply);
  for (const auto& entry : expected) {
    CHECK_STR(http_result(http_get(rig.server, entry.first)), "200 " + entry.second);
  }
  CHECK_STR(http_result(http_get(rig.server, "schema/v2?callback=cb")), "400 ");
  CHECK_STR(http_result(http_get(rig.server, "schema?callback=a-b")), "400 ");

  // a slow reader gets it in small pieces
  {
    TestClient slow(SOCK_STREAM, rig.server.http_port(), 1024);
    slow.send("GET /schema/v2 HTTP/1.1\r\n\r\n");
    std::string response;
    const int64_t end = test_ms() + 10000;
    while (!slow.closed() && test_ms() < end) {
      CHECK(rig.server.run_once(0));
      response += slow.read(100);
    }
    CHECK_STR(http_result(response), "200 " + extended.text);
  }

  // `cap` is as long as answers get
  TestClient udp(SOCK_DGRAM, rig.server.udp_port());
  const std::string cap = exchange(rig.server, udp, "cap\r\n");
  CHECK(cap.size() > 400);
  CHECK_STR(http_result(http_get(rig.server, "cap")), "200 {\"value\": \"" + cap.substr(0, cap.size() - 2) + "\"}");
}

// Drives an HttpClient directly on a socket pair: the kernel buffers of a TCP connection would take the whole
// schema at once.
void test_interrupted_schema() {
  Node root("Rig", kRoot);
  std::vector<std::unique_ptr<Node>> nodes;
  for (int i = 0; i < 20; ++i) {
    nodes.push_back(std::make_unique<Node>("Rig", kRoot));
    CHECK_EQ(root.register_child(("p" + std::to_string(i)).c_str(), ("node" + std::to_string(i)).c_str(), *nodes[i]),
             LANOT_OK);
  }
  Dispatcher dispatcher(root, platform);
  ServerOptions options;
  options.http_response_timeout = 100;
  const HttpContext context = {dispatcher, root, options};
  const std::string request = "GET /schema/v2 HTTP/1.1\r\n\r\n";

  for (const bool change : {true, false}) {
    int pair[2];
    CHECK_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, pair), 0);
    const int size = 1;  // the kernel makes it its minimum
    setsockopt(pair[0], SOL_SOCKET, SO_SNDBUF, &size, sizeof size);
    CHECK_EQ(fcntl(pair[0], F_SETFL, O_NONBLOCK), 0);
    CHECK_EQ(write(pair[1], request.data(), request.size()), static_cast<ssize_t>(request.size()));

    static HttpClient client;
    client.open(pair[0], 0, 1000);
    client.step(context, true, 1000);
    CHECK(client.is_open());
    CHECK(client.wants_write());
    std::string response(100000, '\0');
    if (change) {
      // the tree changes under way: the response ends early instead of mixing two versions
      nodes.pop_back();
    } else {
      CHECK_EQ(client.check_time(context, 1099), 1u);
      CHECK(client.is_open());
      CHECK_EQ(client.check_time(context, 1100), UINT32_MAX);
    }
    size_t length = 0;
    ssize_t count = 0;
    while ((count = recv(pair[1], &response[length], response.size() - length, MSG_DONTWAIT)) > 0) {
      length += static_cast<size_t>(count);
      if (client.is_open()) client.step(context, false, 1001);
    }
    CHECK(!client.is_open());
    CHECK_EQ(count, 0);
    StringSink sink;
    write_extended_schema(dispatcher, sink);
    CHECK(length > 0 && length < sink.text.size());
    close(pair[1]);
  }
}

void test_cross_origin() {
  const std::string header = "\r\nAccess-Control-Allow-Origin: *\r\n";
  {
    Rig rig;
    CHECK(http_get(rig.server, "version").find(header) != std::string::npos);
    CHECK(http_get(rig.server, "schema/v2").find(header) != std::string::npos);
  }
  ServerOptions options = loopback_options();
  options.cross_origin = false;
  Rig rig(options);
  for (const char* target : {"version", "schema", "schema/v2", "favicon.ico", "nosuch", "version?callback=cb"}) {
    CHECK(http_get(rig.server, target).find("Access-Control") == std::string::npos);
  }
  g_silent_calls = 0;
  CHECK_STR(http_result(http_get(rig.server, "api/silent?callback=cb")), "403 ");
  CHECK_STR(http_result(http_get(rig.server, "api/silent?x=1&callback")), "403 ");
  CHECK_STR(http_result(http_get(rig.server, "schema?callback=cb")), "403 ");
  CHECK_EQ(g_silent_calls, 0);
  CHECK_STR(http_result(http_get(rig.server, "api/silent")), "200 {\"value\": null}");
  CHECK_EQ(g_silent_calls, 1);
}

// Bytes of every kind, several times the buffer, that end as a gzip file does
std::vector<unsigned char> test_page() {
  std::vector<unsigned char> page(5 * kMaxReply + 123);
  for (size_t i = 0; i < page.size(); ++i) page[i] = static_cast<unsigned char>(i * 7 + i / 256);
  const unsigned char trailer[] = {0x01, 0x23, 0xab, 0xcd, 0x00, 0xff, 0x10, 0x00};
  std::copy(std::begin(trailer), std::end(trailer), page.end() - 8);
  return page;
}

void test_page_requests() {
  const std::vector<unsigned char> page = test_page();
  const std::string bytes(page.begin(), page.end());
  ServerOptions options = loopback_options();
  options.page = {page.data(), page.size()};
  options.http_response_timeout = 5000;
  Rig rig(options);
  NetworkServer& server = rig.server;
  const auto request = [&](const std::string& line, const std::string& headers = "") {
    return http_request(server, line + " HTTP/1.1\r\nHost: x\r\n" + headers + "\r\n");
  };
  const auto head = [&](const std::string& status) {
    return "HTTP/1.1 " + status + "\r\nServer: ps-1.2.3\r\nContent-Type: text/html; charset=utf-8\r\n"
           "Content-Encoding: gzip\r\nCache-Control: no-cache\r\nETag: \"0123abcd00ff1000\"\r\nContent-Length: " +
           std::to_string(page.size()) + "\r\n\r\n";
  };

  for (const char* target : {"/", "/index.html", "/?x=1", "/index.html?callback=cb", "/?%zz"}) {
    CHECK(request(std::string("GET ") + target) == head("200 OK") + bytes);
  }
  CHECK_STR(request("HEAD /"), head("200 OK"));

  // only the same page saves sending it
  const std::string same = "\"0123abcd00ff1000\"\r\n";
  CHECK_STR(request("GET /", "If-None-Match: " + same), head("304 Not Modified"));
  CHECK_STR(request("GET /index.html", "if-none-match: W/" + same), head("304 Not Modified"));
  CHECK_STR(request("HEAD /", "If-None-Match: " + same), head("304 Not Modified"));
  for (const char* other : {"If-None-Match: \"0123abcd00ff1001\"\r\n", "If-None-Match:\r\n",
                            "If-Match: \"0123abcd00ff1000\"\r\n", "If-None-Match: 0123abcd00ff1000\r\n"}) {
    CHECK(request("GET /", other) == head("200 OK") + bytes);
  }

  // everything else answers as without a page
  for (const char* target : {"index.htm", "index.html/", "INDEX.HTML", "/", "api/", "hub/v1/devices", "%69ndex.html"}) {
    CHECK_STR(http_result(http_get(server, target)), "404 ");
  }
  CHECK_STR(http_result(http_get(server, "version")), "200 {\"value\": \"1.2.3/4.5.6\"}");
  CHECK_STR(http_result(request("POST /")), "405 ");
  g_silent_calls = 0;
  for (const char* target : {"/api/silent", "/favicon.ico", "/schema", "/nosuch"}) {
    CHECK_STR(http_result(request(std::string("HEAD ") + target)), "405 ");
  }
  CHECK_EQ(g_silent_calls, 0);

  // a slow reader gets it in small pieces, and a change in the node tree meanwhile does not matter
  {
    TestClient slow(SOCK_STREAM, server.http_port(), 1024);
    slow.send("GET / HTTP/1.1\r\n\r\n");
    std::string response;
    Node extra("Rig", kRoot);
    const int64_t end = test_ms() + 10000;
    for (int round = 0; !slow.closed() && test_ms() < end; ++round) {
      if (round == 5) CHECK_EQ(rig.root.register_child("x", "extra", extra), LANOT_OK);
      CHECK(server.run_once(0));
      response += slow.read(100);
    }
    CHECK(response == head("200 OK") + bytes);
  }

  // the longest version that is shown still leaves room for the head
  platform.system.server_version = "0123456789012345678901234567890123456789";
  CHECK(request("GET /", "If-None-Match: " + same).find("ps-01234567890123456789012345678901\r\n") != std::string::npos);
  platform.system = FakePlatform().system;
}

// The answers of an image that was built without the page
void test_no_page() {
  ServerOptions options = loopback_options();
  const unsigned char byte = 0;
  for (const size_t size : {size_t{0}, sizeof byte}) {
    options.page = {size == 0 ? nullptr : &byte, size};
    Rig rig(options);
    CHECK_STR(http_result(http_get(rig.server, "")), "404 ");
    CHECK_STR(http_result(http_get(rig.server, "index.html")), "404 ");
    CHECK_STR(http_result(http_request(rig.server, "HEAD / HTTP/1.1\r\n\r\n")), "405 ");
  }
}

void test_lifecycle() {
  // nothing runs before start()
  Node root("Rig", kRoot);
  Dispatcher dispatcher(root, platform);
  ServerOptions options = loopback_options();
  NetworkServer first(dispatcher, root, options);
  CHECK(!first.run_once(0));
  CHECK_EQ(first.http_port(), 0);
  CHECK(first.start());
  CHECK(first.start());
  CHECK(first.udp_port() != 0 && first.tcp_port() != 0 && first.http_port() != 0);

  // a port that is taken: all or nothing, and it says why
  options.http_port = first.http_port();
  NetworkServer second(dispatcher, root, options);
  const size_t logged = platform.logged.size();
  CHECK(!second.start());
  CHECK(!second.started());
  CHECK_EQ(second.udp_port(), 0);
  CHECK_EQ(platform.logged.size(), logged + 1);
  CHECK(platform.logged.back().find("cannot open http port") != std::string::npos);
  options.udp_port = first.udp_port();
  options.http_port = 0;
  NetworkServer third(dispatcher, root, options);
  CHECK(!third.start());

  // stop() closes the clients, and the port can be used again at once
  TestClient client(SOCK_STREAM, first.tcp_port());
  CHECK_STR(exchange(first, client, "version\r\n"), kVersion);
  options.udp_port = -1;
  options.http_port = -1;
  options.tcp_port = first.tcp_port();
  first.stop();
  client.read_all();
  CHECK(client.closed());
  NetworkServer fourth(dispatcher, root, options);
  CHECK(fourth.start());
  CHECK_EQ(fourth.udp_port(), 0);
  CHECK_EQ(fourth.http_port(), 0);
  TestClient again(SOCK_STREAM, fourth.tcp_port());
  CHECK_STR(exchange(fourth, again, "version\r\n"), kVersion);
  CHECK(first.start());
  pump(first);
}

// Waits for the peer, unlike TestClient.
std::string blocking_read(TestClient& client) {
  std::string data;
  const int64_t end = test_ms() + 5000;
  while (data.empty() && !client.closed() && test_ms() < end) {
    data = client.read_all();
    usleep(1000);
  }
  return data;
}

void test_run() {
  class StoppingPlatform : public FakePlatform {
   public:
    NetworkServer* server = nullptr;
    void request_stop() override { server->request_stop(); }
  } own;
  Node root("Rig", kRoot);
  Dispatcher dispatcher(root, own);
  FakeAuthStore no_key;
  dispatcher.auth().begin(no_key, "a0b1c2d3e4f5", true);
  // run() opens the ports itself, so they have to be known before
  uint16_t port = 0;
  {
    NetworkServer probe(dispatcher, root, loopback_options());
    CHECK(probe.start());
    port = probe.tcp_port();
  }
  ServerOptions options = loopback_options();
  options.tcp_port = port;
  NetworkServer server(dispatcher, root, options);
  own.server = &server;

  // `die` is answered before the server stops, and it can be started again
  for (int i = 0; i < 2; ++i) {
    bool result = false;
    std::thread thread([&] { result = server.run(); });
    std::unique_ptr<TestClient> client;
    for (int attempt = 0; attempt < 1000; ++attempt) {
      const int fd = socket(AF_INET, SOCK_STREAM, 0);
      sockaddr_in address = {};
      address.sin_family = AF_INET;
      address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      address.sin_port = htons(port);
      const bool up = connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0;
      close(fd);
      if (up) break;
      usleep(1000);
    }
    client = std::make_unique<TestClient>(SOCK_STREAM, port);
    client->send("die\r\n");
    CHECK_STR(blocking_read(*client), "ok\r\n");
    thread.join();
    CHECK(result);
    CHECK(!server.started());
  }
}

uint32_t g_setup_client = 0;
uint32_t g_setup_local = 0;
int g_asked = 0;

// Who may leave out the signature is decided per connection, and never for a datagram.
void test_setup_clients() {
  static const lanot_command_t kJoin[] = {
      {"join", "j", true, LANOT_SIGNED_OR_SETUP, echo, LANOT_ACTION, LANOT_TYPE_STRING, nullptr, nullptr},
      LANOT_COMMAND_END};
  Node root("Rig", kJoin);
  Dispatcher dispatcher(root, platform);
  FakeAuthStore no_key;
  dispatcher.auth().begin(no_key, "a0b1c2d3e4f5");
  FakeNameStore names;
  dispatcher.name().begin(names);
  const std::string refused = "Refused: this device has no key yet";
  for (const bool setup : {false, true}) {
    ServerOptions options = loopback_options();
    if (setup) {
      options.is_setup_client = [](uint32_t client, uint32_t local) {
        g_setup_client = client;
        g_setup_local = local;
        ++g_asked;
        return true;
      };
    }
    NetworkServer server(dispatcher, root, options);
    CHECK(server.start());
    TestClient udp(SOCK_DGRAM, server.udp_port());
    TestClient tcp(SOCK_STREAM, server.tcp_port());
    CHECK_STR(exchange(server, udp, "j\rx=1\n"), refused + "\r\n");
    CHECK_EQ(g_asked, 0);
    CHECK_STR(exchange(server, tcp, "j\rx=1\n"), setup ? "1\r\n" : refused + "\r\n");
    // The name of the device, in both forms. Anyone may read it
    CHECK_STR(exchange(server, udp, u8"name Kj\u00f8kken & bod\r\n"), refused + "\r\n");
    CHECK_STR(exchange(server, tcp, u8"name Kj\u00f8kken & bod\r\nname\r\n"),
              setup ? u8"ok\r\nKj\u00f8kken & bod\r\n" : refused + "\r\nNone\r\n");
    CHECK_STR(exchange(server, udp, "name\r\n"), setup ? u8"Kj\u00f8kken & bod\r\n" : "None\r\n");
    CHECK_STR(http_result(http_get(server, "name?value=B%C3%A5t%20%26%20bod")),
              setup ? "200 {\"value\": \"ok\"}" : "403 {\"value\": \"" + refused + "\"}");
    CHECK_STR(http_result(http_get(server, "name")), setup ? "200 {\"value\": \"B\\u00e5t & bod\"}" : "200 {\"value\": null}");
    CHECK_STR(http_result(http_get(server, "j?x=1")), setup ? "200 {\"value\": \"1\"}" : "403 {\"value\": \"" + refused + "\"}");
  }
  CHECK_EQ(g_asked, 6);  // once for each command over TCP and HTTP
  CHECK_EQ(g_setup_client, htonl(INADDR_LOOPBACK));
  CHECK_EQ(g_setup_local, htonl(INADDR_LOOPBACK));
}

void test_out_of_sockets() {
  Rig rig;
  TestClient udp(SOCK_DGRAM, rig.server.udp_port());
  TestClient waiting(SOCK_STREAM, rig.server.http_port());
  rlimit before = {};
  getrlimit(RLIMIT_NOFILE, &before);
  const int lowest_free = dup(0);
  close(lowest_free);
  rlimit limited = before;
  limited.rlim_cur = static_cast<rlim_t>(lowest_free);
  CHECK_EQ(setrlimit(RLIMIT_NOFILE, &limited), 0);
  int rounds = 0;
  for (const int64_t end = test_ms() + 150; test_ms() < end; ++rounds) CHECK(rig.server.run_once(50));
  CHECK(rounds < 20);  // waits instead of trying all the time
  udp.send("version\r\n");
  pump(rig.server);
  CHECK_STR(udp.read_all(), kVersion);
  CHECK_EQ(setrlimit(RLIMIT_NOFILE, &before), 0);
  pump_for(rig.server, 150);
  CHECK_STR(status_of(exchange(rig.server, waiting, "GET /version HTTP/1.1\r\n\r\n")), "200 ");
}

// Random pieces of valid and invalid input on all servers; the sanitizers and the answers afterwards tell.
void test_random_input() {
  ServerOptions options = loopback_options();
  options.http_header_pause = 1;
  options.http_request_timeout = 5;
  options.tcp_idle = 0;
  Rig rig(options);
  std::mt19937 random(20261224);
  const std::vector<std::string> pieces = {"\r", "\n", "\r\n", "GET /", " HTTP/1.1\r\n", "Host: x\r\n", "?", "&", "=",
                                           "x", "e", "e\rx=1\n", "cap", "schema", "schema/v2", "callback=", "quit\r\n",
                                           "version\r\n", "api/echo", std::string(1, '\0'), "\xff\xc3", "h\r\n",
                                           std::string(700, 'z'), std::string(3000, '\n')};
  std::vector<std::unique_ptr<TestClient>> clients;
  for (int i = 0; i < 6000; ++i) {
    if (clients.size() < 8) {
      const bool udp = random() % 4 == 0;
      const uint16_t port = udp ? rig.server.udp_port()
                                : random() % 2 == 0 ? rig.server.tcp_port() : rig.server.http_port();
      clients.push_back(std::make_unique<TestClient>(udp ? SOCK_DGRAM : SOCK_STREAM, port));
    }
    const size_t index = random() % clients.size();
    std::string data;
    for (size_t count = random() % 5; count > 0; --count) data += pieces[random() % pieces.size()];
    if (!data.empty()) clients[index]->send(data);
    if (random() % 3 == 0) clients[index]->read(random() % 100 + 1);
    if (random() % 10 == 0 || clients[index]->closed()) clients.erase(clients.begin() + static_cast<long>(index));
    if (!rig.server.run_once(0)) break;
  }
  clients.clear();
  pump_for(rig.server, 50);
  TestClient udp(SOCK_DGRAM, rig.server.udp_port());
  TestClient tcp(SOCK_STREAM, rig.server.tcp_port());
  CHECK_STR(exchange(rig.server, udp, "version\r\n"), kVersion);
  CHECK_STR(exchange(rig.server, tcp, "version\r\n"), kVersion);
  CHECK_STR(status_of(http_get(rig.server, "version")), "200 ");
}

}  // namespace

int main() {
  core_init(&platform, &hal);
  CHECK_EQ(lanot_register_builtin_modules(), LANOT_OK);
  test_udp();
  test_udp_peers();
  test_tcp();
  test_tcp_limits();
  test_tcp_slow_reader();
  test_http_parser();
  test_http_condition();
  test_http();
  test_http_limits();
  test_tcp_per_address();
  test_http_per_address();
  test_http_waiting_timeout();
  test_rate_limiter();
  test_attempts();
  test_invalid_utf8();
  test_schemas();
  test_interrupted_schema();
  test_cross_origin();
  test_page_requests();
  test_no_page();
  test_lifecycle();
  test_run();
  test_setup_clients();
  test_out_of_sockets();
  test_random_input();
  return check::report();
}
