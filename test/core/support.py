# coding=utf-8
"""
Shared helpers for the prometheus tests. Importing this module puts the framework and the MicroPython mockups on
sys.path, so the tests run under plain CPython:

    python3 -m unittest discover -s test/core -v
"""
import os
import socket
import struct
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
for _path in ('src/core', 'tools/micropython-mockup'):
    sys.path.insert(0, os.path.join(ROOT, *_path.split('/')))

import prometheus  # noqa: E402


class Node(prometheus.Prometheus):
    def __init__(self):
        prometheus.Prometheus.__init__(self)
        self.calls = list()

    @prometheus.Registry.register('Node', 'e', str)
    def echo(self, value=None, **kwargs):
        self.calls.append(value)
        return value

    @prometheus.Registry.register('Node', 'i', int)
    def integer(self, value=0, **kwargs):
        return int(value)


class FakeSocket(object):
    """
    Stands in for an accepted client socket. Each item in incoming is returned by recv, or raised if it is an exception
    """
    def __init__(self, incoming=(), send_error=None):
        self.incoming = list(incoming)
        self.send_error = send_error
        self.sent = b''
        self.closed = False
        self.timeout = 0

    def recv(self, size):
        if len(self.incoming) == 0:
            raise OSError(11, 'EAGAIN')
        item = self.incoming.pop(0)
        if isinstance(item, Exception):
            raise item
        return item

    def readinto(self, view):
        data = self.recv(len(view))
        view[0:len(data)] = data
        return len(data)

    def send(self, data):
        if self.send_error is not None:
            raise self.send_error
        self.sent += bytes(data)
        return len(data)

    def sendto(self, data, addr):
        return self.send(data)

    def settimeout(self, timeout):
        self.timeout = timeout

    def close(self):
        self.closed = True


class FakeListener(object):
    """
    Stands in for a listening socket. Each item in clients is accepted, or raised if it is an exception
    """
    def __init__(self, *clients):
        self.clients = list(clients)

    def accept(self):
        if len(self.clients) == 0:
            raise OSError(11, 'EAGAIN')
        client = self.clients.pop(0)
        if isinstance(client, Exception):
            raise client
        return client, ('192.0.2.1', 1000 + len(self.clients))

    def setsockopt(self, *args):
        pass

    def bind(self, addr):
        pass

    def listen(self, backlog):
        pass

    def settimeout(self, timeout):
        pass

    def close(self):
        pass


def start_server(server):
    """
    Run pre_loop on an ephemeral loopback port and return the address
    """
    server.pre_loop(bind_host='127.0.0.1', bind_port=0)
    sock = getattr(server.socket, '_sock', server.socket)
    return sock.getsockname()


def stop_server(server):
    server.post_loop()


def tick(server, times=5):
    for _ in range(times):
        server.loop_tick()
        time.sleep(0.005)


def receive(sock):
    """
    Read until the peer goes quiet or closes
    """
    sock.settimeout(0.2)
    data = b''
    while True:
        try:
            chunk = sock.recv(4096)
        except OSError:
            return data
        if chunk == b'':
            return data
        data += chunk


def reset(sock):
    """
    Close with a RST instead of a FIN
    """
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0))
    sock.close()
