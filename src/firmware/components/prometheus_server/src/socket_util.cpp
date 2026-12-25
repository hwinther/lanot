#include "socket_util.hpp"

#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <time.h>

#include <cerrno>

#include "prometheus/args.hpp"
#include "prometheus/reply.hpp"

namespace prometheus {

uint32_t now_ms() {
  timespec time = {};
  clock_gettime(CLOCK_MONOTONIC, &time);
  return static_cast<uint32_t>(static_cast<uint64_t>(time.tv_sec) * 1000 +
                               static_cast<uint64_t>(time.tv_nsec) / 1000000);
}

bool set_nonblocking(int fd) {
  const int flags = fcntl(fd, F_GETFL, 0);
  return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

bool would_block() {
  const int error = errno;
  if (error == EINTR || error == EAGAIN) return true;
#if EWOULDBLOCK != EAGAIN
  if (error == EWOULDBLOCK) return true;
#endif
  return false;
}

Origin origin_of(int fd, uint32_t address, const ServerOptions& options) {
  sockaddr_in local = {};
  socklen_t length = sizeof local;
  if (options.is_setup_client == nullptr || getsockname(fd, reinterpret_cast<sockaddr*>(&local), &length) != 0) {
    return Origin::kNetwork;
  }
  return options.is_setup_client(address, local.sin_addr.s_addr) ? Origin::kSetup : Origin::kNetwork;
}

void run_frame(Dispatcher& dispatcher, const Frame& frame, BufferSink& sink, Origin origin) {
  Args args;
  // The Python version cannot decode these either, and stays silent. An unknown command is silent in any case.
  if (!valid_utf8(frame.args, frame.args_length)) return;
  if (!args.parse(frame.args, frame.args_length)) return;
  Reply reply(sink, ReplyFormat::kText);
  dispatcher.handle(frame.command, frame.command_length, args, reply, origin);
  if (sink.overflowed()) {
    // Half an answer would look like a whole one
    sink.clear();
    dispatcher.platform().log(LANOT_LOG_ERROR, "server: an answer was too long and is not sent");
  }
}

}  // namespace prometheus
