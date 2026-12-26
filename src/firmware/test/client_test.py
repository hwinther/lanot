#!/usr/bin/env python3
"""Runs the generated Python clients against the C++ servers with the configuration of nodetest, and the MicroPython ones.

    python3 src/firmware/test/client_test.py <nodetest_sim>

Uses test/clients/nodetest.py and both clients in deploy/clients/nodetestclient.py, on CPython with the mocks in
tools/micropython-mockup. The devices are made up, see nodetest_sim.cpp and micropython_sim.py. Also checks that the files
in deploy/clients have the sending and receiving code of src/core/client_proxy_generator.py.
"""
import contextlib
import io
import json
import pathlib
import runpy
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
import warnings

REPO = pathlib.Path(__file__).resolve().parents[3]
FIRMWARE = REPO / 'src/firmware'
for directory in ('src/core', 'tools/micropython-mockup', '.'):
    sys.path.insert(0, str(REPO / directory))
sys.dont_write_bytecode = True
warnings.simplefilter('ignore', SyntaxWarning)

import client_proxy_generator  # noqa: E402
from deploy.clients import localtestclient, nodetestclient  # noqa: E402
from prometheus.misc import CommandRefused  # noqa: E402
from prometheus.signing import sign_command  # noqa: E402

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
    """nodetest_sim with nodetest.conf, after some replacements in it. `allow_unsigned` adds that option, which is not shipped."""

    def __init__(self, program, address, *replacements, allow_unsigned=False):
        text = (FIRMWARE / 'devices/nodetest/nodetest.conf').read_text()
        if allow_unsigned:
            text = 'allow_unsigned = true\n' + text
        for old, new in replacements:
            assert old in text
            text = text.replace(old, new)
        self.folder = tempfile.TemporaryDirectory()
        config = pathlib.Path(self.folder.name) / 'nodetest.conf'
        config.write_text(text)
        self.start([program, address, str(FIRMWARE / 'boards/nodemcu-32s.conf'), str(config)])

    def start(self, command):
        self.log = pathlib.Path(self.folder.name) / 'log'
        with self.log.open('w') as log:
            self.process = subprocess.Popen(command, stdout=log)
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


class MicroPythonDevice(Device):
    """micropython_sim.py"""

    def __init__(self, address):
        self.folder = tempfile.TemporaryDirectory()
        self.start([sys.executable, '-u', str(FIRMWARE / 'test/micropython_sim.py'), address])
        self.wait_for('(http/json)')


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
    """A new client for each call."""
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
# Longer than what the clients once read in one piece, 20 bytes over UDP and 10 over TCP. The temperature takes 0.75 s. One
# client for all of them, because the danger is to be one answer behind.
LONG = [
    ('ads.read', b'100 200 300 26400'),
    ('ds1307.value', b'2018-9-28T18:33:35Z'),
    ('nano.infrain', b"b'1' b'23' b'3210'"),
    ('cap', None),  # see check_long
    ('dsb.value', b'25.0625'),
    ('adc1.read', b'1234'),
]


def check_long(kind, make_client):
    with quiet():
        client = make_client()
    for path, expected in LONG:
        answer = call(client, path, {})
        if path == 'cap':
            check('%s cap, over 100 bytes with all of %s' % (kind, answer),
                  len(answer or b'') > 100 and {b'ar', b'b0', b'sst', b'dv', b'sv'} <= set(answer.split()), True)
        else:
            check('%s %s' % (kind, path), answer, expected)
    client.socket.close()


def ask(command):
    with socket.create_connection((DEVICE, 9195), timeout=5) as connection:
        connection.sendall(command + b'\r\n')
        return connection.makefile('rb').readline().rstrip(b'\r\n')


def schema():
    with urllib.request.urlopen('http://%s:8080/schema/v2' % DEVICE, timeout=5) as response:
        return json.load(response)


def test_not_open():
    """No shipped configuration of nodetest opens the protected commands."""
    paths = sorted((FIRMWARE / 'devices/nodetest').glob('*.conf'))
    check('configurations', [path.name for path in paths], ['nodetest.conf', 'nodetest.esp8266.conf'])
    for path in paths:
        check('allow_unsigned in ' + path.name, 'allow_unsigned' in path.read_text(), False)


def test_shipped(program):
    """The configuration as it is, with everything that it looks for connected, and without a key."""
    with Device(program, DEVICE) as device:
        for kind, make_client in (('udp', udp_client), ('tcp', tcp_client)):
            for path, arguments, expected in SAME:
                check('%s %s' % (kind, path), call_once(make_client, path, arguments), expected)
            for path, arguments, _expected in OPTIONAL:
                if not path.startswith('max') or kind == 'udp':  # each takes 5 s over TCP
                    check('%s %s, turned off' % (kind, path), call_once(make_client, path, arguments), None)
            check_long(kind, make_client)
            call_once(make_client, 'reset', {})
        # HTTP has the same commands under /cap and such. The answer comes with a head, so it is over 200 bytes
        answer = call(localtestclient.LocalTestJsonRestClient(DEVICE), 'cap', {})
        check('http cap', answer, ask(b'cap'))
        # The same, for a client that reads a whole line
        check('ads', ask(b'adv'), b'100 200 300 26400')
        check('ds1307', ask(b'dsv'), b'2018-9-28T18:33:35Z')
        check('nano', ask(b'naii'), b"b'1' b'23' b'3210'")
        commands = ask(b'cap')
        print('cap is %d bytes: %s' % (len(commands), commands.decode()))
        check('cap', {b'ar', b'b0', b'sst', b'dv', b'sv'} <= set(commands.split()), True)

        # Without a key the protected commands are refused, also the `reset` of the clients above
        check('auth without a key', ask(b'auth'), b'lanot1 a0b1c2d3e4f5 0 nokey')
        for command in (b'reset', b'die', b'ota', b'os', b'connect ssid:password', b'name x'):
            check(command, ask(command), b'Refused: this device has no key yet')
        try:
            urllib.request.urlopen('http://%s:8080/reset' % DEVICE, timeout=5).close()
            check('http reset', 'answered', 'refused')
        except urllib.error.HTTPError as error:
            check('http reset', error.code, 403)
            error.close()
        call_once(tcp_client, 'die', {})
        check('version after die', ask(b'version'), VERSION)
        check('reset', device.lines().count('reset'), 0)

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


def test_signed(program):
    """tools/send_command.py, and that the device takes nothing else."""
    def send(key_file, *arguments):
        command = [sys.executable, str(FIRMWARE / 'tools/send_command.py'), '--key-file', str(key_file), DEVICE, *arguments]
        result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=30)
        return result.returncode, result.stdout.decode().strip()

    with tempfile.TemporaryDirectory() as folder, Device(program, DEVICE) as device:
        key = pathlib.Path(folder) / 'key'
        key.write_text(bytes(range(32)).hex() + '\n')
        wrong = pathlib.Path(folder) / 'wrong'
        wrong.write_text(bytes(range(1, 33)).hex())
        check('no key', ask(b'reset'), b'Refused: this device has no key yet')
        check('no key, signed', send(key, 'reset'), (1, 'Refused: this device has no key yet'))
        check('key over the network', ask(b'key ' + bytes(range(32)).hex().encode()),
              b'Refused: only on the setup network or the serial console')
        device.process.send_signal(signal.SIGUSR1)  # someone at the console sets the test key
        device.wait_for('Key stored')
        check('auth', ask(b'auth'), b'lanot1 a0b1c2d3e4f5 0 key')
        check('unsigned', ask(b'reset'), b'Refused: needs a signature')
        check('wrong key', send(wrong, 'reset'), (1, 'Refused: wrong signature'))
        check('signed', send(key, 'reset'), (0, 'ok'))
        check('signed again', send(key, 'reset'), (0, 'ok'))
        check('auth afterwards', ask(b'auth'), b'lanot1 a0b1c2d3e4f5 2 key')
        check('with arguments', send(key, 'dsv', 'value=2024-01-02T03:04:05Z'), (0, '2024-1-2T03:04:05Z'))
        check('characters', send(key, 'sst', 'text=a & b=\u00e6%20+'), (0, 'a & b=\u00e6%20+'))
        check('reset', device.lines().count('reset'), 2)

        # The name of the device: open to read, signed to set, and the same text on every way in
        name = 'Bl\u00e5b\u00e6r & \u00f8l'
        check('no name', ask(b'name'), b'None')
        check('name unsigned', ask(b'name Loft'), b'Refused: needs a signature')
        check('name', send(key, 'name', 'value=' + name), (0, 'ok'))
        check('name afterwards', ask(b'name'), name.encode())
        check('name in the schema', schema()['name'], name)
        check('device in the schema', schema()['device'], 'NodeTest')
        check('uname with a name', ask(b'uname').split()[1], b'NodeTest')
        check('name with a line break', send(key, 'name', 'value=a\u2028b'),
              (0, 'A name cannot have control or invisible characters'))

        # The generated clients
        clients = (('udp', udp_client), ('tcp', tcp_client),
                   ('http', lambda: localtestclient.LocalTestJsonRestClient(DEVICE)))
        for kind, make_client in clients:
            with quiet():
                client = make_client()
            client.set_device_key(key.read_text())
            check(kind + ' reset', call(client, 'reset', {}), b'ok')
            check(kind + ' name', client.signed(b'name', value='Bl\u00e5b\u00e6r_' + kind), b'ok')
            check(kind + ' name afterwards', ask(b'name'), ('Bl\u00e5b\u00e6r_' + kind).encode())
            check(kind + ' clock', client.signed(b'dsv', value='2024-01-02T03:04:05Z'), b'2024-1-2T03:04:05Z')
            client.set_device_key(wrong.read_text())
            try:
                check(kind + ' wrong key', call(client, 'reset', {}), 'CommandRefused')
            except CommandRefused as error:
                check(kind + ' wrong key', str(error), 'Refused: wrong signature')
            client.socket.close()
        check('reset by clients', device.lines().count('reset'), 5)
        check('die', send(key, 'die'), (0, 'ok'))
        check('exit code after die', device.process.wait(10), 0)


def test_signing():
    """The vectors in auth_test.cpp"""
    def mac(command, number, **arguments):
        return sign_command(bytes(range(32)), b'a0b1c2d3e4f5', command, arguments, number)['_mac']
    check('reset', mac(b'reset', 1), '6288733fbbb9463ac1eb767958b9295643e7460cb6e1d390aed1f55e26c13b83')
    check('os', mac('os', 2), '45b09574ffd948eb6a291b348f5958c65f8eb6c9f279f81bf2c12715d8c5844e')
    check('wc', mac(b'wc', 3, ssid='My net & more', password='p\u00e4=ss'.encode()),
          '482928e665ca373b7e39009f45565133fc5d74b0a649d1206fcbf0b1bac4fcd5')


def test_open_until_there_is_a_key(program):
    """allow_unsigned = true, in a build of one's own: it must not weaken a device with a key."""
    with Device(program, DEVICE, allow_unsigned=True) as device:
        check('open auth', ask(b'auth'), b'lanot1 a0b1c2d3e4f5 0 unsigned')
        check('open reset', ask(b'reset'), b'ok')
        check('open name', ask('name Stue p\u00e5 hj\u00f8rnet'.encode()), b'ok')
        check('open name afterwards', ask(b'name'), 'Stue p\u00e5 hj\u00f8rnet'.encode())
        device.process.send_signal(signal.SIGUSR1)  # someone at the console sets the test key
        device.wait_for('Key stored')
        check('auth with a key', ask(b'auth'), b'lanot1 a0b1c2d3e4f5 0 key')
        for command in (b'reset', b'die', b'os', b'name x', b'name\rvalue=x', b'dsv\rvalue=2024-01-02T03:04:05Z'):
            check(command, ask(command), b'Refused: needs a signature')
        check('resets', device.lines().count('reset'), 1)

    # `reset` and `die` of the generated clients without a key, as they were made for
    with Device(program, DEVICE, allow_unsigned=True) as device:
        for make_client in (udp_client, tcp_client):
            call_once(make_client, 'reset', {})
        check('version after reset', ask(b'version'), VERSION)
        check('resets by clients', device.lines().count('reset'), 2)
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


def test_micropython():
    # A new server for each kind: without #34 the TCP server stops when a client disconnects
    for kind, make_client in (('udp', udp_client), ('tcp', tcp_client)):
        with MicroPythonDevice(DEVICE):
            check_long('MicroPython ' + kind, make_client)
    with MicroPythonDevice(DEVICE):
        answer = call(localtestclient.LocalTestJsonRestClient(DEVICE), 'cap', {})
        check('MicroPython http cap', answer is not None and len(answer) > 100, True)


def test_pieces():
    """Answers that TCP delivers in pieces, or not at all, and one over UDP that is late."""
    def serve(listener, connections):
        for pieces in connections:
            connection = listener.accept()[0]
            for piece in pieces:
                if piece is None:
                    connection.recv(100)
                else:
                    connection.sendall(piece)
                    time.sleep(0.05)
            connection.close()

    def start(port, *connections):
        listener = socket.create_server((DEVICE, port))
        thread = threading.Thread(target=serve, args=(listener, connections))
        thread.start()
        return listener, thread

    long_answer = b' '.join(b'command%d' % n for n in range(300))
    listener, thread = start(
        9195,
        [None, b'100 200', b' 300 26400\r', b'\n', None, long_answer[:1000], long_answer[1000:] + b'\r\n', None, b'half'],
        [None, b'1234\r\n'])
    client = tcp_client()
    check('in pieces', call(client, 'ads.read', {}), b'100 200 300 26400')
    check('long and in pieces', call(client, 'cap', {}), long_answer)
    check('half an answer', call(client, 'ads.read', {}), None)
    check('after half an answer', call(client, 'adc1.read', {}), b'1234')
    client.close_socket()
    thread.join()
    listener.close()

    listener, thread = start(8080, [None, b'HTTP/1.1 200 OK\r\nContent-Le', b'ngth: 14\r\n\r\n', b'{"value"', b': "a"}'],
                             [None, b'HTTP/1.1 404 Not found\r\n'])
    client = localtestclient.LocalTestJsonRestClient(DEVICE)
    check('http in pieces', call(client, 'version', {}), b'a')
    check('http without a complete head', call(client, 'version', {}), None)
    thread.join()
    listener.close()

    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as device:
        device.bind((DEVICE, 9195))
        with quiet():
            client = udp_client()
        client.timeout = 0.1
        check('no answer', call(client, 'dsb.value', {}), None)
        device.sendto(b'25.0625\r\n', ('127.0.0.1', 9195))  # late
        time.sleep(0.1)
        device.sendto(b'9999\r\n', ('127.0.0.1', 9195))
        with quiet():
            client.send(b'ar')
        device.sendto(b'1234\r\n', ('127.0.0.1', 9195))
        check('after a late answer', client.recv(), b'1234')
        client.socket.close()


def test_generated():
    paths = sorted((REPO / 'deploy/clients').glob('*client*.py'))
    check('generated clients', len(paths), 13)
    for path in paths:
        source = path.read_text()
        check('%s, after `client_proxy_generator.py refresh`, unchanged' % path.name,
              client_proxy_generator.refresh_client(source) == source, True)


if __name__ == '__main__':
    test_generated()
    test_pieces()
    test_micropython()
    test_not_open()
    test_shipped(sys.argv[1])
    test_optional(sys.argv[1])
    test_signing()
    test_signed(sys.argv[1])
    test_open_until_there_is_a_key(sys.argv[1])
    print('%d checks passed, %d failed' % (checks - failures, failures))
    sys.exit(1 if failures else 0)
