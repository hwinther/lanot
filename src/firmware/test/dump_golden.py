#!/usr/bin/env python3
"""Dump what the MicroPython implementation answers, as golden files for the C++ host tests.

The node trees below are built with the real `prometheus` package on CPython, on top of the mocks in
tools/micropython-mockup, and driven through the real UDP, TCP and HTTP/JSON servers with a fake socket.
The C++ tests build the same trees, replay the requests found in the golden files and compare.

    python3 src/firmware/test/dump_golden.py            # rewrite the golden files
    python3 src/firmware/test/dump_golden.py --check    # fail if they are out of date

File format: one request per line, followed by one line starting with "  < " holding the result.
Bytes outside printable ASCII, and the backslash, are written as \\xNN, \\r, \\n or \\\\.
"""
import contextlib
import difflib
import gc
import io
import json
import os
import pathlib
import sys
import time
import types
import warnings

HERE = pathlib.Path(__file__).resolve().parent
REPO = HERE.parents[2]
GOLDEN = HERE / 'golden'

for directory in ('src/devices/esp8266-nodetest', 'src/devices/cpython-local-test', 'src/core',
                  'tools/micropython-mockup'):
    sys.path.insert(0, str(REPO / directory))
sys.dont_write_bytecode = True
warnings.simplefilter('ignore', SyntaxWarning)

import machine  # noqa: E402
import prometheus  # noqa: E402
import prometheus.server  # noqa: E402
import prometheus.server.socketserver.jsonrest as jsonrest  # noqa: E402
import prometheus.server.socketserver.tcp as tcp  # noqa: E402
import prometheus.server.socketserver.udp as udp  # noqa: E402

ADDRESS = ('192.0.2.1', 9195)


def escape(data):
    if isinstance(data, str):
        data = data.encode('utf-8')
    out = ''
    for byte in data:
        if byte == 0x5c:
            out += '\\\\'
        elif byte == 0x0d:
            out += '\\r'
        elif byte == 0x0a:
            out += '\\n'
        elif 0x20 <= byte < 0x7f:
            out += chr(byte)
        else:
            out += '\\x%02x' % byte
    return out


class FakeSocket(object):
    """Stands in for usocket.socket: hands out queued input and records what is sent."""

    def __init__(self, *_args):
        self.incoming = []
        self.sent = b''

    def _ignore(self, *_args):
        pass

    setsockopt = bind = listen = settimeout = close = _ignore

    def recvfrom(self, _size):
        return self.incoming.pop(0), ADDRESS

    def sendto(self, data, _address):
        self.sent += data

    def accept(self):
        return self.incoming.pop(0), ADDRESS

    def readinto(self, view):
        request = self.incoming.pop(0)
        view[:] = request + b'\x00' * (len(view) - len(request))
        return len(request)

    def send(self, data):
        self.sent += data
        return len(data)

    sendall = send


class FakeTcpSocket(FakeSocket):
    """The listening socket hands out itself as the one client; each queued item is one read."""
    accepted = False

    def accept(self):
        if self.accepted:
            raise OSError(11, 'EAGAIN')
        self.accepted = True
        return self, ADDRESS

    def recv(self, _size):
        if not self.incoming:
            raise OSError(11, 'EAGAIN')
        return self.incoming.pop(0)


# region Node trees
def tree_localtest():
    import localtest
    return localtest.LocalTest()


def tree_nodetest():
    """The nodetest device with every supported I2C device answering on the bus."""
    for name in ('at24c32n', 'ds1307', 'ccs811', 'CCS811', 'ads1x15', 'bmp280', 'hdc1080', 'max7219'):
        # driver libraries that are not part of the mocks; they are only constructed, never used
        module = types.ModuleType(name)
        module.__getattr__ = lambda _name: (lambda *_args, **_kwargs: types.SimpleNamespace())
        sys.modules.setdefault(name, module)
    machine.I2C.scan = lambda self: [0x08, 0x3c, 0x40, 0x48, 0x57, 0x5a, 0x68, 0x76]
    import nodetest
    return nodetest.NodeTest()


class RgbLed(prometheus.Prometheus):
    @prometheus.Registry.register('RgbLed', 'c', str)
    def colour(self, **kwargs):
        return 'red'


class Plain(prometheus.Prometheus):
    @prometheus.Registry.register('Plain', 'a', str)
    def first(self, **kwargs):
        return 'plain'

    @prometheus.Registry.register('Plain', 'uptime', str)
    def shadowed(self, **kwargs):
        return 'never reached, the built-in command wins'


class Hub(prometheus.Prometheus):
    @prometheus.Registry.register('Hub', 'p')
    def poke(self, **kwargs):
        pass


class Quirks(prometheus.Prometheus):
    """Everything in the remap and schema code that is easy to get subtly wrong."""

    def __init__(self):
        prometheus.Prometheus.__init__(self)

        def pin(number):
            return machine.Pin(number, machine.Pin.OUT)

        # the prefix is inherited from the last prefixed Led, which then loses its commands
        self.register(prefix='l', led1=prometheus.Led(pin(1)))
        self.register(led2=prometheus.Led(pin(2), inverted=True, state=True))
        self.register(prefix='x', led3=prometheus.Led(pin(3)))
        self.register(led4=prometheus.Led(pin(4), inverted=True, state=False))
        # class name lookup is by substring, first cached class wins
        self.register(rgb1=RgbLed())
        self.register(prefix='w', rgb2=RgbLed())
        self.register(rgb3=RgbLed())
        # an empty prefix is cached as well
        self.register(prefix='', bare1=prometheus.Digital(pin(5)))
        self.register(bare2=prometheus.Digital(pin(6), inverted=True))
        # no prefix to inherit: takes over the root command 'a' but keeps its position
        self.register(plain=Plain())
        # nesting; the prefix is not combined with the prefix of the parent
        hub = Hub()
        self.register(prefix='h', hub=hub)
        inner = Hub()
        hub.register(prefix='i', inner=inner)
        inner.register(prefix='j', adc=prometheus.Adc(1))
        hub.register(prefix='q', root=prometheus.Adc(2))
        # schema keys drop every 'root.', so these collide: 'root.subroot.a' and 'root.suba'
        subroot = Hub()
        self.register(prefix='s', subroot=subroot)
        subroot.register(prefix='n', a=prometheus.Adc(3))
        self.register(prefix='m', suba=prometheus.Adc(4))
        self.register(prefix='o', root=prometheus.Digital(pin(7)))
        # registering a name again replaces the node in place
        self.register(prefix='g', again=prometheus.Led(pin(8)))
        self.register(prefix='z', last=prometheus.Led(pin(9)))
        self.register(prefix='k', again=prometheus.Digital(pin(10)))

    @prometheus.Registry.register('Quirks', 'a', str)
    def zeta(self, **kwargs):
        return 'zeta'

    @prometheus.Registry.register('Quirks', 'z')
    def alpha(self, **kwargs):
        pass

    @prometheus.Registry.register('Quirks', 'die', str)
    def die(self, **kwargs):
        return 'a registered command comes before die and reset'
# endregion


COMMON_UDP = [b'cap\r\n', b'uname\r\n', b'version\r\n', b'sysinfo\r\n', b'uptime\r\n', b'nosuchcommand\r\n', b'\r\n',
              b'die\r\n', b'reset\r\n']
COMMON_HTTP = ['', 'schema', 'schemauri', 'schema?callback=jQuery1_2', 'schemauri?callback=cb&_=1', 'cap', 'version',
               'uptime?callback=cb', 'nosuch', 'api/nosuch/value', 'api', 'API/x']

REQUESTS = {
    'localtest': (
        [b'%d\r\n' % number for number in range(1, 9)] +
        [b'8\rinput=hello\n', b'8\rinput=a=b\n', b'8\rinput\n', b'8\rinput=\n', b'8\rother=1&input=2&input=3\n',
         'bv', b'b1\r\n', b'bv\r\n', b'b0\r\n', b'bv\r\n', b'bv\rvalue=true\n', b'bv\r\n', b'bv\rvalue=TrUe\n',
         b'bv\rvalue=1\n', b'bv\r\n', b'bv\rvalue\n', b'bv\r\n', b'bv\rvalue=false\n', b'bv\r\n', b'rv\r\n',
         # several commands in one datagram, a missing \n, and a command split over two datagrams
         b'tv\r\nhr\r\ndv\r\n', b'uptime\r', b'upt', b'ime\r\n', b'8\rinput=\xc3\xa6 \\ "q"\n'],
        ['api/test%d' % number for number in range(1, 9)] +
        ['api/test8?input=hello', 'api/test8?input=a"b\\c/d', 'api/test8?input=\u00e6\u20ac\U0001f600\x7f\x01\t',
         'api/test8?input&callback=cb', 'api/test8?input=1&callback=a.b_$1', 'api/blue_led/on', 'api/blue_led/value',
         'api/blue_led/value?value=false', 'api/blue_led/value?callback=cb', 'api/blue_led/off?callback=cb',
         'api/digital0/value', 'api/hygrometer/read', 'api/dht11/value', 'api/dht11/measure', 'bv', '8?input=x',
         'api/blue_led', 'api/blue_led/value/']),
    'nodetest': ([], []),
    'quirks': (
        [b'a\r\n', b'z\r\n', b'v\r\n', b'xv\r\n', b'x1\r\n', b'xv\r\n', b'lv\r\n', b'lv\rvalue=false\n', b'lv\r\n',
         b'xc\r\n', b'wc\r\n', b'jr\r\n', b'kv\r\n', b'g1\r\n', b'hp\r\n'],
        ['api/led1/value', 'api/led2/value', 'api/plain/first', 'api/plain/shadowed', 'api/zeta', 'api/alpha',
         'api/hub/inner/adc/read', 'api/root/value', 'api/hub/root/read']),
}

# On one TCP connection, one read per item. ASCII only: the Python TCP server stops on anything else.
TCP = [b'cap\r\n', b'version\r\n', b'nosuchcommand\r\n', b'\r\n', b'upt', b'ime\r\n', b'uptime\r', b'\n',
       b'bv\rvalue=true\n', b'bv\r\n', b'1\r\n2\r\n4\r\n3\r\n', b'8\rinput=hello\ncap\r\n', b'bv\rvalue=false\nb', b'v\r\n',
       b'die\r\n', b'reset\r\n']
# Whole responses, head included. The Python answer to an unknown URL is not a complete HTTP response.
RAW = [b'GET /version HTTP/1.1\r\nHost: test\r\n\r\n', b'GET /api/blue_led/value HTTP/1.1\r\nHost: test\r\n\r\n',
       b'GET /api/test8?input=x&callback=cb HTTP/1.1\r\nHost: test\r\n\r\n', b'GET /schemauri HTTP/1.0\r\n\r\n',
       b'GET /schema?callback=cb HTTP/1.1\r\nHost: test\r\n\r\n', b'GET /favicon.ico HTTP/1.1\r\n\r\n',
       # what the generated clients send: no empty line at the end
       b'GET /1 HTTP/1.1\r\nHost: 192.0.2.1\r\n']

ARGS = [b'', b'a', b'a=1', b'a=1&b', b'a=1&b=2&a=3', b'a=b=c', b'=x', b'a=', b'a=1&', b'&', b'a&a=1', b'a=1&a',
        b'a=%20+x', b'a\rb=1']
FRAMES = [b'cap\r\n', b'cap\r', b'1\rvalue=true\n', b'1\ra\rb\n', b'a\r\nb\rx=1\nc\r\n', b'\r\n', b'\n\n\na\r\n',
          b'noend\n', b'\rargs\n', b'a\r\n\nb\r\n', b'8\rtext=hello world&x=1\n']
FLOATS = [0.0, -0.0, 1.0, -1.5, 0.1, 23.4, 100.0, 25.1234, 1e15, 1e16, 1.5e16, 123456789012345680.0, 0.0001, 0.00012345,
          1e-05, 1.234e-07, 1 / 3, 2 / 3, 1e22, 1e100, 1.7976931348623157e308, 5e-324, 4095.0, -273.15]


def patch_platform():
    """Fixed platform values, and the branches that a device runs instead of the CPython ones."""
    prometheus.is_micro = True
    prometheus.__version__ = '4.5.6'
    prometheus.server.__version__ = '1.2.3'
    os.uname = lambda: ('esp32', 'esp32', '1.2.0', 'v1.2-3-gabc', 'Test board')
    os.statvfs = lambda _path: (4096, 0, 0, 333)
    gc.mem_free = lambda: 98765
    time.time = lambda: 4242
    machine.reset = lambda: None


def dump_tree(name, node):
    udp_requests, http_requests = REQUESTS[name]
    udp_server = udp.UdpSocketServer(node, socketwrapper=FakeSocket)
    udp_server.pre_loop()
    json_server = jsonrest.JsonRestServer(node, socketwrapper=FakeSocket)
    json_server.pre_loop()

    lines = []
    for key, method in node.cached_remap.items():
        assert key == method.command_key
        lines.append('command %s %s %s %s %s' % (key, method.class_name, method.logical_path, method.method_name,
                                                 'reply' if method.return_type else 'silent'))
    for url, method in node.cached_urls.items():
        lines.append('url %s %s' % (url.decode('ascii'), method.command_key))

    for request in COMMON_UDP + udp_requests:
        if isinstance(request, str):
            request = request.encode('ascii') + b'\r'
        udp_server.socket.incoming.append(request)
        udp_server.socket.sent = b''
        udp_server.loop_tick()
        lines += ['udp ' + escape(request), '  < ' + escape(udp_server.socket.sent)]

    for target in COMMON_HTTP + http_requests:
        client = FakeSocket()
        client.incoming.append(b'GET /' + target.encode('utf-8') + b' HTTP/1.1\r\nHost: test\r\n\r\n')
        json_server.socket.incoming.append(client)
        json_server.loop_tick()
        head, _, body = client.sent.partition(b'\r\n\r\n')
        status = head.split(b' ')[1].decode('ascii')
        lines += ['http ' + escape(target), '  < ' + escape(status + ' ' + body.decode('ascii')).rstrip()]
    return lines


def dump_server(node):
    lines = []
    tcp_server = tcp.TcpSocketServer(node, socketwrapper=FakeTcpSocket)
    tcp_server.pre_loop()
    for segment in TCP:
        tcp_server.socket.incoming.append(segment)
        tcp_server.socket.sent = b''
        tcp_server.loop_tick()
        lines += ['tcp ' + escape(segment), '  < ' + escape(tcp_server.socket.sent)]

    json_server = jsonrest.JsonRestServer(node, socketwrapper=FakeSocket)
    json_server.pre_loop()
    for request in RAW:
        client = FakeSocket()
        client.incoming.append(request)
        json_server.socket.incoming.append(client)
        json_server.loop_tick()
        lines += ['raw ' + escape(request), '  < ' + escape(client.sent)]
    return lines


def dump_values():
    lines = []
    for args in ARGS:
        parsed = prometheus.parse_args(args)
        # insertion order, like the dict
        text = ' '.join('[%s]' % key if value is True else '[%s]=[%s]' % (key, value) for key, value in parsed.items())
        lines += ['args ' + escape(args), '  < ' + escape(text)]
    for data in FRAMES:
        buffer = prometheus.Buffer(split_chars='\n', end_chars='\r')
        buffer.parse(data)
        text = b' '.join(b'[%s][%s]' % (packet.packet, packet.args) for packet in buffer.Packets)
        lines += ['frames ' + escape(data), '  < ' + escape(text)]
    for value in FLOATS:
        lines += ['float %.17g' % value, '  < %s %s' % (value, json.dumps({'value': value}))]
    return lines


def main():
    check = '--check' in sys.argv[1:]
    outputs = {}
    log = io.StringIO()
    with contextlib.redirect_stdout(log):
        trees = {'localtest': tree_localtest(), 'nodetest': tree_nodetest(), 'quirks': Quirks()}
        patch_platform()
        for name, node in trees.items():
            outputs[name] = dump_tree(name, node)
        outputs['values'] = dump_values()
        outputs['server'] = dump_server(tree_localtest())

    stale = False
    for name, lines in outputs.items():
        path = GOLDEN / (name + '.txt')
        text = '\n'.join(line.rstrip() for line in lines) + '\n'
        if not check:
            GOLDEN.mkdir(exist_ok=True)
            path.write_text(text, encoding='ascii', newline='\n')
            print('wrote %s (%d lines)' % (path.relative_to(REPO), len(lines)))
            continue
        current = path.read_text(encoding='ascii') if path.exists() else ''
        if current != text:
            stale = True
            sys.stdout.writelines(difflib.unified_diff(current.splitlines(True), text.splitlines(True),
                                                       'golden/%s.txt' % name, 'python implementation'))
        else:
            print('%s.txt is up to date' % name)
    return 1 if stale else 0


if __name__ == '__main__':
    sys.exit(main())
