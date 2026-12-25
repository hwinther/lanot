#!/usr/bin/env python3
"""Runs the existing Python clients, unchanged, against the C++ servers with the configuration of nodetest.

    python3 src/firmware/test/client_test.py <nodetest_sim>

Uses test/clients/nodetest.py and both clients in deploy/clients/nodetestclient.py, on CPython with the mocks in
tools/micropython-mockup. The devices are made up, see nodetest_sim.cpp. What the clients cannot do is written down here
as well, so that a change shows.
"""
import contextlib
import io
import pathlib
import runpy
import socket
import subprocess
import sys
import tempfile
import time
import warnings

REPO = pathlib.Path(__file__).resolve().parents[3]
FIRMWARE = REPO / 'src/firmware'
for directory in ('src/core', 'tools/micropython-mockup', '.'):
    sys.path.insert(0, str(REPO / directory))
sys.dont_write_bytecode = True
warnings.simplefilter('ignore', SyntaxWarning)

from deploy.clients import nodetestclient  # noqa: E402

DEVICE = '127.0.0.2'  # another address than the client, because both sides of UDP use port 9195
VERSION = b'v1.20.0-12-gabcdef0/v1.20.0-12-gabcdef0'
checks = failures = 0


def check(name, actual, expected):
    global checks, failures
    checks += 1
    if actual != expected:
        failures += 1
        print('FAILED: %s is %r, not %r' % (name, actual, expected))


class Device(object):
    """nodetest_sim with nodetest.conf, after some replacements in it."""

    def __init__(self, program, address, *replacements):
        text = (FIRMWARE / 'devices/nodetest/nodetest.conf').read_text()
        for old, new in replacements:
            assert old in text
            text = text.replace(old, new)
        self.folder = tempfile.TemporaryDirectory()
        config = pathlib.Path(self.folder.name) / 'nodetest.conf'
        config.write_text(text)
        self.log = pathlib.Path(self.folder.name) / 'log'
        with self.log.open('w') as log:
            self.process = subprocess.Popen(
                [program, address, str(FIRMWARE / 'boards/nodemcu-32s.conf'), str(config)], stdout=log)
        self.wait_for('listening on')

    def lines(self):
        return self.log.read_text().splitlines()

    def wait_for(self, text, seconds=20):
        end = time.time() + seconds
        while not any(text in line for line in self.lines()):
            if time.time() > end or self.process.poll() is not None:
                raise SystemExit('no "%s" in:\n%s' % (text, self.log.read_text()))
            time.sleep(0.05)

    def __enter__(self):
        return self

    def __exit__(self, *_args):
        if self.process.poll() is None:
            self.process.kill()
        self.process.wait()
        self.folder.cleanup()


def udp_client():
    return nodetestclient.NodeTestUdpClient(DEVICE, bind_host='127.0.0.1')


def tcp_client():
    return nodetestclient.NodeTestTcpClient(DEVICE)


@contextlib.contextmanager
def quiet():
    with contextlib.redirect_stdout(io.StringIO()):
        yield


def call(client, path, arguments):
    method = client
    for name in path.split('.'):
        method = getattr(method, name)
    with quiet():
        return method(**arguments)


def call_once(make_client, path, arguments):
    """A new client for each call: after an answer that it could not read, a client is one answer behind."""
    with quiet():
        client = make_client()
    try:
        return call(client, path, arguments)
    finally:
        if client.socket is not None:
            client.socket.close()


# What both clients get. Without a reply in the client, the answer is None as well.
SAME = [
    ('uname', {}, b'esp32 NodeTest v1.20.0-12-gabcdef0 v6.1.1 nodemcu-32s ESP-IDF'),
    ('version', {}, VERSION),
    ('sysinfo', {}, b'0.00MB vfs free, 180.00KB mem free'),
    ('adc1.read', {}, b'1234'),
    ('dht11.value', {}, b'23c40'),
    ('dht11.measure', {}, None),
    ('dht11.temperature', {}, b'23'),
    ('dht11.humidity', {}, b'40'),
    ('nano.digital_in', {'pin': '4'}, b'True'),
    ('nano.digital_out', {'pin': '4', 'value': '1'}, None),
    ('nano.infraout', {'device': '1', 'code': '5'}, None),
    ('ssd.text', {'text': 'Hello'}, b'Hello'),
    # Not in nodetest today, in either version. The clients were generated in 2018
    ('integrated_led.on', {}, None),
    ('integrated_led.off', {}, None),
    ('integrated_led.value', {}, None),
    # Removed from the C++ version
    ('tftpd', {}, None),
]
# Turned off in nodetest.conf: (command, arguments, answer when turned on)
OPTIONAL = [
    ('max.brightness', {'value': '5'}, b'5'),
    ('max.text', {'text': 'Hi'}, b'Hi'),
    ('neopixel.set', {'r': '1', 'g': '2', 'b': '3'}, None),
    ('neopixel.set_pixel', {'pixel': '0', 'r': '20'}, None),
    ('neopixel.write', {}, None),
]
# (command, answer over UDP, answer over TCP). The answers on the wire are those of the Python version, see golden/. The
# client reads one piece of an answer and gives up when that is not all: 20 bytes over UDP and 10 over TCP, or 100 for
# `cap`. Over UDP it also waits no longer than half a second.
LIMITED = [
    ('ads.read', b'100 200 300 26400', None),
    ('ds1307.value', b'2018-9-28T18:33:35Z', None),
    ('nano.infrain', b"b'1' b'23' b'3210'", None),
    ('cap', None, None),
    ('dsb.value', None, b'25.0625'),  # last: over UDP the answer comes later, and the next client would get it
]


def ask(command):
    with socket.create_connection((DEVICE, 9195), timeout=5) as connection:
        connection.sendall(command + b'\r\n')
        return connection.makefile('rb').readline().rstrip(b'\r\n')


def test_shipped(program):
    """The configuration as it is, with everything that it looks for connected."""
    with Device(program, DEVICE) as device:
        for kind, make_client in (('udp', udp_client), ('tcp', tcp_client)):
            for path, arguments, expected in SAME:
                check('%s %s' % (kind, path), call_once(make_client, path, arguments), expected)
            for path, arguments, _expected in OPTIONAL:
                if not path.startswith('max') or kind == 'udp':  # each takes 5 s over TCP
                    check('%s %s, turned off' % (kind, path), call_once(make_client, path, arguments), None)
            for path, *expected in LIMITED:
                check('%s %s' % (kind, path), call_once(make_client, path, {}), expected[kind == 'tcp'])
            call_once(make_client, 'reset', {})
        # All of it is there, for a client that reads a whole line
        check('ads', ask(b'adv'), b'100 200 300 26400')
        check('ds1307', ask(b'dsv'), b'2018-9-28T18:33:35Z')
        check('nano', ask(b'naii'), b"b'1' b'23' b'3210'")
        commands = ask(b'cap')
        print('cap is %d bytes: %s' % (len(commands), commands.decode()))
        check('cap', {b'ar', b'b0', b'sst', b'dv', b'sv'} <= set(commands.split()), True)
        check('reset', device.lines().count('reset'), 2)

        # test/clients/nodetest.py as it is, except that its connection ends up here
        connect = socket.socket.connect
        output = io.StringIO()
        try:
            socket.socket.connect = lambda self, address: connect(self, (DEVICE, address[1]))
            with contextlib.redirect_stdout(output):
                runpy.run_path(str(REPO / 'test/clients/nodetest.py'))
        finally:
            socket.socket.connect = connect
        check('nodetest.py', output.getvalue().splitlines()[-1], 'tcp: %s' % VERSION)

        call_once(tcp_client, 'die', {})
        check('exit code after die', device.process.wait(10), 0)


def test_optional(program):
    """With NeoPixel and MAX7219 turned on, and the display updated all the time."""
    replacements = [('enabled = false', 'enabled = true'), ('interval = 300', 'interval = 5')]
    with Device(program, DEVICE, *replacements) as device:
        for kind, make_client in (('udp', udp_client), ('tcp', tcp_client)):
            for path, arguments, expected in OPTIONAL:
                check('%s %s' % (kind, path), call_once(make_client, path, arguments), expected)

        # One connection, while LocalEvents reads the sensors
        client = tcp_client()
        times = []
        updates = len([line for line in device.lines() if line.startswith('display:')])
        end = time.time() + 12
        while time.time() < end:
            start = time.time()
            check('ar', call(client, 'adc1.read', {}), b'1234')
            times.append(1000 * (time.time() - start))
            time.sleep(0.002)
        client.socket.close()
        shown = [line for line in device.lines() if line.startswith('display:')]
        print('%d times `ar` during %d updates of the display: %.1f ms on average, %.1f ms at most'
              % (len(times), len(shown) - updates, sum(times) / len(times), max(times)))
        check('updates', len(shown) - updates >= 2, True)
        # Less than the time a DS18B20 takes, with room for a busy machine
        check('longest wait', max(times) < 500, True)
        print(shown[-1])
        check('display', shown[-1].startswith(
            'display: |eCO2 ppm 400| |TVOC ppb 7| |temp 25.08| |pres 100656| |alt 55  18:33:35| |23C 40%'), True)


if __name__ == '__main__':
    test_shipped(sys.argv[1])
    test_optional(sys.argv[1])
    print('%d checks passed, %d failed' % (checks - failures, failures))
    sys.exit(1 if failures else 0)
