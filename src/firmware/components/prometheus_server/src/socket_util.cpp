#include "socket_util.hpp"

#include <fcntl.h>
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

void run_frame(Dispatcher& dispatcher, const Frame& frame, BufferSink& sink) {
  Args args;
  // The Python version cannot decode these either, and stays silent. An unknown command is silent in any case.
  if (!valid_utf8(frame.args, frame.args_length)) return;
  if (!args.parse(frame.args, frame.args_length)) return;
  Reply reply(sink, ReplyFormat::kText);
  dispatcher.handle(frame.command, frame.command_length, args, reply);
  if (sink.overflowed()) {
    // Half an answer would look like a whole one
    sink.clear();
    dispatcher.platform().log(LANOT_LOG_ERROR, "server: an answer was too long and is not sent");
  }
}

}  // namespace prometheus
