# coding=utf-8
# generated at 2018-10-12 21:38:39
import prometheus
import socket
import time
import gc
import json
import prometheus.crypto
import prometheus.misc
import prometheus.psocket
import prometheus.logging as logging

gc.collect()


# region LocalTestUdpClient
class LocalTestUdpClientDigital0(prometheus.Prometheus):
    def __init__(self, send, recv):
        prometheus.Prometheus.__init__(self)
        self.send = send
        self.recv = recv

    @prometheus.Registry.register('LocalTestUdpClientDigital0', 'tv', str)
    def value(self, **kwargs):
        self.send(b'tv', **kwargs)
        return self.recv()


class LocalTestUdpClientRedLed(prometheus.Prometheus):
    def __init__(self, send, recv):
        prometheus.Prometheus.__init__(self)
        self.send = send
        self.recv = recv

    @prometheus.Registry.register('LocalTestUdpClientRedLed', 'rv', str)
    def value(self, **kwargs):
        self.send(b'rv', **kwargs)
        return self.recv()

    @prometheus.Registry.register('LocalTestUdpClientRedLed', 'r0')
    def off(self, **kwargs):
        self.send(b'r0', **kwargs)

    @prometheus.Registry.register('LocalTestUdpClientRedLed', 'r1')
    def on(self, **kwargs):
        self.send(b'r1', **kwargs)


class LocalTestUdpClientBlueLed(prometheus.Prometheus):
    def __init__(self, send, recv):
        prometheus.Prometheus.__init__(self)
        self.send = send
        self.recv = recv

    @prometheus.Registry.register('LocalTestUdpClientBlueLed', 'bv', str)
    def value(self, **kwargs):
        self.send(b'bv', **kwargs)
        return self.recv()

    @prometheus.Registry.register('LocalTestUdpClientBlueLed', 'b0')
    def off(self, **kwargs):
        self.send(b'b0', **kwargs)

    @prometheus.Registry.register('LocalTestUdpClientBlueLed', 'b1')
    def on(self, **kwargs):
        self.send(b'b1', **kwargs)


class LocalTestUdpClientHygrometer(prometheus.Prometheus):
    def __init__(self, send, recv):
        prometheus.Prometheus.__init__(self)
        self.send = send
        self.recv = recv

    @prometheus.Registry.register('LocalTestUdpClientHygrometer', 'hr', str)
    def read(self, **kwargs):
        self.send(b'hr', **kwargs)
        return self.recv()


class LocalTestUdpClientDht11(prometheus.Prometheus):
    def __init__(self, send, recv):
        prometheus.Prometheus.__init__(self)
        self.send = send
        self.recv = recv

    @prometheus.Registry.register('LocalTestUdpClientDht11', 'dv', str)
    def value(self, **kwargs):
        self.send(b'dv', **kwargs)
        return self.recv()

    @prometheus.Registry.register('LocalTestUdpClientDht11', 'dt', str)
    def temperature(self, **kwargs):
        self.send(b'dt', **kwargs)
        return self.recv()

    @prometheus.Registry.register('LocalTestUdpClientDht11', 'dm')
    def measure(self, **kwargs):
        self.send(b'dm', **kwargs)

    @prometheus.Registry.register('LocalTestUdpClientDht11', 'dh', str)
    def humidity(self, **kwargs):
        self.send(b'dh', **kwargs)
        return self.recv()


class LocalTestUdpClient(prometheus.misc.RemoteTemplate):
    def __init__(self, remote_host, remote_port=9195, bind_host='', bind_port=9195):
        prometheus.misc.RemoteTemplate.__init__(self)
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.socket.bind((bind_host, bind_port))
        logging.info('listening on %s:%d' % (bind_host, bind_port))
        self.socket.settimeout(0)
        self.remote_addr = (remote_host, remote_port)
        self.buffers = dict()
        self.splitChars = b'\n'
        self.endChars = b'\r'
        self.answer_size = 2050  # a datagram has to be read at once: 2048 is the most that a device answers, and \r\n
        self.timeout = 2  # seconds. A DS18x20 takes 0.75, and twice that when another client has just asked as well
        
        self.blue_led = LocalTestUdpClientBlueLed(self.send, self.recv)
        self.register(blue_led=self.blue_led)
        self.dht11 = LocalTestUdpClientDht11(self.send, self.recv)
        self.register(dht11=self.dht11)
        self.digital0 = LocalTestUdpClientDigital0(self.send, self.recv)
        self.register(digital0=self.digital0)
        self.hygrometer = LocalTestUdpClientHygrometer(self.send, self.recv)
        self.register(hygrometer=self.hygrometer)
        self.red_led = LocalTestUdpClientRedLed(self.send, self.recv)
        self.register(red_led=self.red_led)

    def send(self, data, **kwargs):
        if len(kwargs) is 0:
            args = b''
        else:
            args = prometheus.args_to_bytes(kwargs)
        self.discard_late_answers()
        self.socket.sendto(data + self.endChars + args + self.splitChars, self.remote_addr)

    def try_recv(self, buffersize):
        try:
            return self.socket.recvfrom(buffersize)  # data, addr
        except prometheus.psocket.socket_error:
            return None, None

    def discard_late_answers(self):
        """An answer that came after the timeout would be taken for the answer to the next command"""
        while self.try_recv(self.answer_size)[0] is not None:
            pass
        self.buffers = dict()

    def recv_once(self, buffersize=None):
        """buffersize is not used, the rest of a datagram would be lost"""
        data, addr = self.try_recv(self.answer_size)
        if data is None:
            return None
        if addr not in self.buffers:
            self.buffers[addr] = prometheus.Buffer(split_chars=self.splitChars, end_chars=self.endChars)
        self.buffers[addr].parse(data)
        bufferpacket = self.buffers[addr].pop()
        if bufferpacket is None:
            return None
        return bufferpacket.packet

    def recv(self, buffersize=None):
        return self.recv_timeout(buffersize, self.timeout)

    def recv_timeout(self, buffersize, timeout):
        """
        :param buffersize: int
        :param timeout: float
        :return: bytes
        """
        timestamp = time.time()
        data = None
        while data is None:
            remaining = timeout - (time.time() - timestamp)
            if remaining <= 0:
                break
            self.socket.settimeout(remaining)
            data = self.recv_once(buffersize)
        self.socket.settimeout(0)
        return data

    @prometheus.Registry.register('LocalTestUdpClient', '1', str)
    def test1(self, **kwargs):
        self.send(b'1', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestUdpClient', '3', str)
    def test3(self, **kwargs):
        self.send(b'3', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestUdpClient', '2', str)
    def test2(self, **kwargs):
        self.send(b'2', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestUdpClient', '5', str)
    def test5(self, **kwargs):
        self.send(b'5', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestUdpClient', '4')
    def test4(self, **kwargs):
        self.send(b'4', **kwargs)

    @prometheus.Registry.register('LocalTestUdpClient', '7', str)
    def test7(self, **kwargs):
        self.send(b'7', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestUdpClient', '6', str)
    def test6(self, **kwargs):
        self.send(b'6', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestUdpClient', '8', str)
    def test8(self, **kwargs):
        self.send(b'8', **kwargs)
        return self.resolve_response(self.recv())

# endregion


# region LocalTestTcpClient
class LocalTestTcpClientDigital0(prometheus.Prometheus):
    def __init__(self, send, recv):
        prometheus.Prometheus.__init__(self)
        self.send = send
        self.recv = recv

    @prometheus.Registry.register('LocalTestTcpClientDigital0', 'tv', str)
    def value(self, **kwargs):
        self.send(b'tv', **kwargs)
        return self.recv()


class LocalTestTcpClientRedLed(prometheus.Prometheus):
    def __init__(self, send, recv):
        prometheus.Prometheus.__init__(self)
        self.send = send
        self.recv = recv

    @prometheus.Registry.register('LocalTestTcpClientRedLed', 'rv', str)
    def value(self, **kwargs):
        self.send(b'rv', **kwargs)
        return self.recv()

    @prometheus.Registry.register('LocalTestTcpClientRedLed', 'r0')
    def off(self, **kwargs):
        self.send(b'r0', **kwargs)

    @prometheus.Registry.register('LocalTestTcpClientRedLed', 'r1')
    def on(self, **kwargs):
        self.send(b'r1', **kwargs)


class LocalTestTcpClientBlueLed(prometheus.Prometheus):
    def __init__(self, send, recv):
        prometheus.Prometheus.__init__(self)
        self.send = send
        self.recv = recv

    @prometheus.Registry.register('LocalTestTcpClientBlueLed', 'bv', str)
    def value(self, **kwargs):
        self.send(b'bv', **kwargs)
        return self.recv()

    @prometheus.Registry.register('LocalTestTcpClientBlueLed', 'b0')
    def off(self, **kwargs):
        self.send(b'b0', **kwargs)

    @prometheus.Registry.register('LocalTestTcpClientBlueLed', 'b1')
    def on(self, **kwargs):
        self.send(b'b1', **kwargs)


class LocalTestTcpClientHygrometer(prometheus.Prometheus):
    def __init__(self, send, recv):
        prometheus.Prometheus.__init__(self)
        self.send = send
        self.recv = recv

    @prometheus.Registry.register('LocalTestTcpClientHygrometer', 'hr', str)
    def read(self, **kwargs):
        self.send(b'hr', **kwargs)
        return self.recv()


class LocalTestTcpClientDht11(prometheus.Prometheus):
    def __init__(self, send, recv):
        prometheus.Prometheus.__init__(self)
        self.send = send
        self.recv = recv

    @prometheus.Registry.register('LocalTestTcpClientDht11', 'dv', str)
    def value(self, **kwargs):
        self.send(b'dv', **kwargs)
        return self.recv()

    @prometheus.Registry.register('LocalTestTcpClientDht11', 'dt', str)
    def temperature(self, **kwargs):
        self.send(b'dt', **kwargs)
        return self.recv()

    @prometheus.Registry.register('LocalTestTcpClientDht11', 'dm')
    def measure(self, **kwargs):
        self.send(b'dm', **kwargs)

    @prometheus.Registry.register('LocalTestTcpClientDht11', 'dh', str)
    def humidity(self, **kwargs):
        self.send(b'dh', **kwargs)
        return self.recv()


class LocalTestTcpClient(prometheus.misc.RemoteTemplate):
    def __init__(self, remote_host, remote_port=9195, bind_host=None, bind_port=9195):
        prometheus.misc.RemoteTemplate.__init__(self)
        self.socket = None  # type: socket.socket
        self.bind_host = bind_host
        self.bind_port = bind_port
        self.remote_addr = (remote_host, remote_port)
        self.received = b''
        self.split_chars = b'\n'
        self.end_chars = b'\r'
        
        self.blue_led = LocalTestTcpClientBlueLed(self.send, self.recv)
        self.register(blue_led=self.blue_led)
        self.dht11 = LocalTestTcpClientDht11(self.send, self.recv)
        self.register(dht11=self.dht11)
        self.digital0 = LocalTestTcpClientDigital0(self.send, self.recv)
        self.register(digital0=self.digital0)
        self.hygrometer = LocalTestTcpClientHygrometer(self.send, self.recv)
        self.register(hygrometer=self.hygrometer)
        self.red_led = LocalTestTcpClientRedLed(self.send, self.recv)
        self.register(red_led=self.red_led)

    def create_socket(self):
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        if self.bind_host is not None:
            logging.notice('bound to %s:%d' % (self.bind_host, self.bind_port))
            self.socket.bind((self.bind_host, self.bind_port))
            self.socket.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.socket.settimeout(5)
        logging.info('Connecting to %s' % repr(self.remote_addr))
        self.socket.connect(self.remote_addr)

    def close_socket(self):
        """The next command opens a new connection"""
        self.received = b''
        if self.socket is not None:
            self.socket.close()
            self.socket = None

    def send_once(self, data, args):
        self.socket.send(data + self.end_chars + args + self.split_chars)

    def send(self, data, **kwargs):
        if len(kwargs) is 0:
            args = b''
        else:
            args = prometheus.args_to_bytes(kwargs)
        if self.socket is None:
            self.create_socket()
        try:
            self.send_once(data, args)
        except prometheus.psocket.socket_error:
            self.close_socket()
            self.create_socket()
            self.send_once(data, args)

    def try_recv(self, buffersize):
        try:
            return self.socket.recvfrom(buffersize)  # data, addr
        except prometheus.psocket.socket_error:
            return None, None

    def recv(self, buffersize=None):
        """
        Reads to the end of the answer, however many pieces it comes in. buffersize is not used.
        Without a whole answer the connection is closed, as the rest would be taken for the answer to the next command.
        """
        end = self.end_chars + self.split_chars
        while self.received.find(end) == -1:
            data = None
            if self.socket is not None:
                data, addr = self.try_recv(500)
            if not data:
                self.close_socket()
                return None
            self.received += data
        answer, self.received = self.received.split(end, 1)
        return answer

    @prometheus.Registry.register('LocalTestTcpClient', '1', str)
    def test1(self, **kwargs):
        self.send(b'1', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestTcpClient', '3', str)
    def test3(self, **kwargs):
        self.send(b'3', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestTcpClient', '2', str)
    def test2(self, **kwargs):
        self.send(b'2', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestTcpClient', '5', str)
    def test5(self, **kwargs):
        self.send(b'5', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestTcpClient', '4')
    def test4(self, **kwargs):
        self.send(b'4', **kwargs)

    @prometheus.Registry.register('LocalTestTcpClient', '7', str)
    def test7(self, **kwargs):
        self.send(b'7', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestTcpClient', '6', str)
    def test6(self, **kwargs):
        self.send(b'6', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestTcpClient', '8', str)
    def test8(self, **kwargs):
        self.send(b'8', **kwargs)
        return self.resolve_response(self.recv())

# endregion


# region LocalTestJsonRestClient
class LocalTestJsonRestClientDigital0(prometheus.Prometheus):
    def __init__(self, send, recv):
        prometheus.Prometheus.__init__(self)
        self.send = send
        self.recv = recv

    @prometheus.Registry.register('LocalTestJsonRestClientDigital0', 'api/digital0/value', str)
    def value(self, **kwargs):
        self.send(b'api/digital0/value', **kwargs)
        return self.recv()


class LocalTestJsonRestClientRedLed(prometheus.Prometheus):
    def __init__(self, send, recv):
        prometheus.Prometheus.__init__(self)
        self.send = send
        self.recv = recv

    @prometheus.Registry.register('LocalTestJsonRestClientRedLed', 'api/red_led/value', str)
    def value(self, **kwargs):
        self.send(b'api/red_led/value', **kwargs)
        return self.recv()

    @prometheus.Registry.register('LocalTestJsonRestClientRedLed', 'api/red_led/on')
    def on(self, **kwargs):
        self.send(b'api/red_led/on', **kwargs)

    @prometheus.Registry.register('LocalTestJsonRestClientRedLed', 'api/red_led/off')
    def off(self, **kwargs):
        self.send(b'api/red_led/off', **kwargs)


class LocalTestJsonRestClientBlueLed(prometheus.Prometheus):
    def __init__(self, send, recv):
        prometheus.Prometheus.__init__(self)
        self.send = send
        self.recv = recv

    @prometheus.Registry.register('LocalTestJsonRestClientBlueLed', 'api/blue_led/value', str)
    def value(self, **kwargs):
        self.send(b'api/blue_led/value', **kwargs)
        return self.recv()

    @prometheus.Registry.register('LocalTestJsonRestClientBlueLed', 'api/blue_led/on')
    def on(self, **kwargs):
        self.send(b'api/blue_led/on', **kwargs)

    @prometheus.Registry.register('LocalTestJsonRestClientBlueLed', 'api/blue_led/off')
    def off(self, **kwargs):
        self.send(b'api/blue_led/off', **kwargs)


class LocalTestJsonRestClientHygrometer(prometheus.Prometheus):
    def __init__(self, send, recv):
        prometheus.Prometheus.__init__(self)
        self.send = send
        self.recv = recv

    @prometheus.Registry.register('LocalTestJsonRestClientHygrometer', 'api/hygrometer/read', str)
    def read(self, **kwargs):
        self.send(b'api/hygrometer/read', **kwargs)
        return self.recv()


class LocalTestJsonRestClientDht11(prometheus.Prometheus):
    def __init__(self, send, recv):
        prometheus.Prometheus.__init__(self)
        self.send = send
        self.recv = recv

    @prometheus.Registry.register('LocalTestJsonRestClientDht11', 'api/dht11/measure')
    def measure(self, **kwargs):
        self.send(b'api/dht11/measure', **kwargs)

    @prometheus.Registry.register('LocalTestJsonRestClientDht11', 'api/dht11/temperature', str)
    def temperature(self, **kwargs):
        self.send(b'api/dht11/temperature', **kwargs)
        return self.recv()

    @prometheus.Registry.register('LocalTestJsonRestClientDht11', 'api/dht11/value', str)
    def value(self, **kwargs):
        self.send(b'api/dht11/value', **kwargs)
        return self.recv()

    @prometheus.Registry.register('LocalTestJsonRestClientDht11', 'api/dht11/humidity', str)
    def humidity(self, **kwargs):
        self.send(b'api/dht11/humidity', **kwargs)
        return self.recv()


class LocalTestJsonRestClient(prometheus.misc.RemoteTemplate):
    def __init__(self, remote_host, remote_port=8080, bind_host=None, bind_port=9195):
        prometheus.misc.RemoteTemplate.__init__(self)
        self.socket = None  # type: socket.socket
        self.bind_host = bind_host
        self.bind_port = bind_port
        self.remote_addr = (remote_host, remote_port)
        
        self.blue_led = LocalTestJsonRestClientBlueLed(self.send, self.recv)
        self.register(blue_led=self.blue_led)
        self.dht11 = LocalTestJsonRestClientDht11(self.send, self.recv)
        self.register(dht11=self.dht11)
        self.digital0 = LocalTestJsonRestClientDigital0(self.send, self.recv)
        self.register(digital0=self.digital0)
        self.hygrometer = LocalTestJsonRestClientHygrometer(self.send, self.recv)
        self.register(hygrometer=self.hygrometer)
        self.red_led = LocalTestJsonRestClientRedLed(self.send, self.recv)
        self.register(red_led=self.red_led)

    def create_socket(self):
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        if self.bind_host is not None:
            logging.notice('bound to %s:%d' % (self.bind_host, self.bind_port))
            self.socket.bind((self.bind_host, self.bind_port))
            self.socket.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.socket.settimeout(5)
        self.socket.connect(self.remote_addr)

    def send_once(self, data, args):
        if len(args) is not 0:
            args = b'?' + args
        request = b'GET /%s%s HTTP/1.1\r\nHost: %s\r\n' % (data, args, self.remote_addr[0].encode('utf-8'))
        self.socket.send(request)

    def send(self, data, **kwargs):
        if len(kwargs) is 0:
            args = b''
        else:
            args = prometheus.args_to_bytes(kwargs)

        self.create_socket()
        self.send_once(data, args)

    def try_recv(self, buffersize):
        try:
            return self.socket.recvfrom(buffersize)  # data, addr
        except prometheus.psocket.socket_error:
            return None, None

    def is_complete(self, response):
        if response.find(b'\r\n\r\n') == -1:
            return False
        head, body = response.split(b'\r\n\r\n', 1)
        for line in head.lower().split(b'\r\n'):
            if line.startswith(b'content-length:'):
                return len(body) >= int(line.split(b':', 1)[1])
        return False

    def recv(self, buffersize=None):
        """Reads until the device closes the connection, or has sent Content-Length bytes. buffersize is not used."""
        response = b''
        while not self.is_complete(response):
            data, addr = self.try_recv(500)
            if not data:
                break
            response += data

        self.socket.close()
        if response.find(b'\r\n\r\n') == -1:
            return None

        head, body = response.split(b'\r\n\r\n', 1)
        json_body = json.loads(body)
        value = json_body['value']

        if type(value) is str or (prometheus.is_py2 and type(value) is unicode):
            value = value.encode('utf-8')

        return value

    @prometheus.Registry.register('LocalTestJsonRestClient', 'v', str)
    def value(self, **kwargs):
        self.send(b'api/blue_led/value', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestJsonRestClient', 'v', str)
    def value(self, **kwargs):
        self.send(b'api/digital0/value', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestJsonRestClient', '1')
    def on(self, **kwargs):
        self.send(b'api/blue_led/on', **kwargs)

    @prometheus.Registry.register('LocalTestJsonRestClient', '2', str)
    def test2(self, **kwargs):
        self.send(b'api/test2', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestJsonRestClient', 'h', str)
    def humidity(self, **kwargs):
        self.send(b'api/dht11/humidity', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestJsonRestClient', '8', str)
    def test8(self, **kwargs):
        self.send(b'api/test8', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestJsonRestClient', 'm')
    def measure(self, **kwargs):
        self.send(b'api/dht11/measure', **kwargs)

    @prometheus.Registry.register('LocalTestJsonRestClient', 't', str)
    def temperature(self, **kwargs):
        self.send(b'api/dht11/temperature', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestJsonRestClient', '6', str)
    def test6(self, **kwargs):
        self.send(b'api/test6', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestJsonRestClient', 'r', str)
    def read(self, **kwargs):
        self.send(b'api/hygrometer/read', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestJsonRestClient', '4')
    def test4(self, **kwargs):
        self.send(b'api/test4', **kwargs)

    @prometheus.Registry.register('LocalTestJsonRestClient', '5', str)
    def test5(self, **kwargs):
        self.send(b'api/test5', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestJsonRestClient', '0')
    def off(self, **kwargs):
        self.send(b'api/red_led/off', **kwargs)

    @prometheus.Registry.register('LocalTestJsonRestClient', '7', str)
    def test7(self, **kwargs):
        self.send(b'api/test7', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestJsonRestClient', '1', str)
    def test1(self, **kwargs):
        self.send(b'api/test1', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestJsonRestClient', 'v', str)
    def value(self, **kwargs):
        self.send(b'api/dht11/value', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestJsonRestClient', '3', str)
    def test3(self, **kwargs):
        self.send(b'api/test3', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestJsonRestClient', 'v', str)
    def value(self, **kwargs):
        self.send(b'api/red_led/value', **kwargs)
        return self.resolve_response(self.recv())

    @prometheus.Registry.register('LocalTestJsonRestClient', '1')
    def on(self, **kwargs):
        self.send(b'api/red_led/on', **kwargs)

    @prometheus.Registry.register('LocalTestJsonRestClient', '0')
    def off(self, **kwargs):
        self.send(b'api/blue_led/off', **kwargs)

# endregion
