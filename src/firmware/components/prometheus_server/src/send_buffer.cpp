#include "prometheus/send_buffer.hpp"

#include <sys/socket.h>
#include <sys/types.h>

#include "socket_util.hpp"

namespace prometheus {

bool SendBuffer::flush(int fd) {
  while (pending()) {
    const ssize_t sent = ::send(fd, data_ + begin_, end_ - begin_, MSG_NOSIGNAL);
    if (sent < 0) return would_block();
    if (sent == 0) return true;
    begin_ += static_cast<size_t>(sent);
  }
  return true;
}

}  // namespace prometheus
