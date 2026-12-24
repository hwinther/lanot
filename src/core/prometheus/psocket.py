# coding=utf-8
import gc
import socket
import prometheus

gc.collect()

if prometheus.is_micro:
    socket_error = Exception
else:
    socket_error = socket.error
# 11 EAGAIN (try again later)
# 110 Connection timed out
# 23 cant read data?
# 10035 WSAEWOULDBLOCK (A non-blocking socket operation could not be completed immediately)
# 103 ECONNABORTED, which is 113 on esp32: the client went away before accept, or lwip ran out of connections
accept_errors = (11, 110, 23, 10035, 103, 113)
