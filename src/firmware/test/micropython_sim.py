#!/usr/bin/env python3
"""The servers of the MicroPython version, on CPython and real sockets, with a node that answers like nodetest.

    python3 src/firmware/test/micropython_sim.py <address>

For client_test.py, which looks for "listening on" in the output. The commands are those of nodetest with everything
connected, so `cap` is long, and the temperature takes as long as a DS18x20 does.
"""
import pathlib
import select
import sys
import time
import warnings

REPO = pathlib.Path(__file__).resolve().parents[3]
for directory in ('src/core', 'tools/micropython-mockup'):
    sys.path.insert(0, str(REPO / directory))
sys.dont_write_bytecode = True
warnings.simplefilter('ignore', SyntaxWarning)

import usocket  # noqa: E402

import prometheus  # noqa: E402
import prometheus.server.multiserver  # noqa: E402
import prometheus.server.socketserver.jsonrest  # noqa: E402
import prometheus.server.socketserver.tcp  # noqa: E402
import prometheus.server.socketserver.udp  # noqa: E402


class HttpSocket(usocket.socket):
    """The server reads a request once. MicroPython waits for it for as long as settimeout says; with that timeout, accept
    raises an error on CPython that the server does not expect. So wait here."""

    def accept(self):
        sock, addr = usocket.socket.accept(self)
        select.select([sock._sock], [], [], 1)
        return sock, addr


ANSWERS = {
    'ar': b'1234',
    'adv': b'100 200 300 26400',
    'dsv': b'2018-9-28T18:33:35Z',
    'naii': b"b'1' b'23' b'3210'",
    'sv': b'25.0625',
    'dv': b'23c40',
}
SILENT = ['b0', 'b1', 'bv', 'dm', 'dt', 'dh', 'mab', 'mat', 'nadi', 'nado', 'naio', 'pv', 'ps', 'psp', 'pwr', 'sst',
          'cv', 'hv', 'ev', 'er', 'ew', 'dsb', 'mal', 'mas', 'maz', 'pc', 'pf', 'ssc', 'ssf', 'ssp']


class Node(prometheus.Prometheus):
    pass


def add_command(command, answer):
    def method(self, **_kwargs):
        if command == 'sv':
            time.sleep(0.75)
        return answer
    method.__name__ = 'command_' + command
    setattr(Node, method.__name__, method)
    prometheus.Registry.register('Node', command, *([] if answer is None else [str]))(method)


for name in SILENT:
    add_command(name, None)
for name, value in ANSWERS.items():
    add_command(name, value)

node = Node()
servers = prometheus.server.multiserver.MultiServer()
servers.add(prometheus.server.socketserver.udp.UdpSocketServer(node), bind_host=sys.argv[1])
servers.add(prometheus.server.socketserver.tcp.TcpSocketServer(node), bind_host=sys.argv[1])
servers.add(prometheus.server.socketserver.jsonrest.JsonRestServer(node, HttpSocket), bind_host=sys.argv[1])
servers.start()
