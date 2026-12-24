# coding=utf-8
import json
import os
import socket
import tempfile
import unittest
from unittest import mock
import support
import prometheus
import prometheus.pollcompat
import prometheus.server
import prometheus.server.console
import prometheus.server.localevents
import prometheus.server.socketserver.jsonrest
import prometheus.server.socketserver.tcp
import prometheus.server.socketserver.udp
import prometheus.server.socketserver.udppoll


class RecordingServer(prometheus.server.Server):
    def __init__(self, instance):
        prometheus.server.Server.__init__(self, instance)
        self.replies = list()

    def reply(self, return_value, source=None, context=None, **kwargs):
        self.replies.append(return_value)


class Dispatch(unittest.TestCase):
    def setUp(self):
        self.server = RecordingServer(support.Node())
        self.server.pre_loop()

    def test_registered_method(self):
        self.assertTrue(self.server.handle_data(b'e', context={'value': 'x'}))
        self.assertEqual(self.server.replies, ['x'])

    def test_empty_command_is_ignored(self):
        for command in (b'', bytes(bytearray()), '', None):
            with mock.patch('prometheus.logging.error') as error:
                self.assertFalse(self.server.handle_data(command))
                error.assert_not_called()

    def test_rename(self):
        with tempfile.TemporaryDirectory() as folder:
            old, new = os.path.join(folder, 'old'), os.path.join(folder, 'new')
            open(old, 'w').close()
            self.server.handle_data('rename %s %s' % (old, new))
            self.assertEqual(os.listdir(folder), ['new'])

    def test_os_command_counts_as_replied(self):
        self.assertTrue(self.server.handle_data('pwd'))
        self.assertFalse(self.server.handle_data('nosuchcommand'))

    def test_undecodable_command(self):
        self.assertFalse(self.server.handle_data(b'\xff\xfe'))

    def test_bad_argument_does_not_stop_the_server(self):
        self.assertFalse(self.server.handle_data(b'i', context={'value': 'abc'}))
        self.assertFalse(self.server.handle_data(b'i', context={'self': 'x'}))
        self.assertEqual(self.server.replies, [])

    def test_device_errors_still_propagate(self):
        method = self.server.instance.cached_remap['e']
        method.method_reference = mock.Mock(side_effect=OSError(110))
        with self.assertRaises(OSError):
            self.server.handle_data(b'e')


class Tcp(unittest.TestCase):
    def setUp(self):
        self.node = support.Node()
        self.server = prometheus.server.socketserver.tcp.TcpSocketServer(self.node)
        self.addr = support.start_server(self.server)
        self.addCleanup(support.stop_server, self.server)

    def connect(self):
        client = socket.create_connection(self.addr)
        self.addCleanup(client.close)
        support.tick(self.server)
        return client

    def ask(self, client, data):
        client.sendall(data)
        support.tick(self.server, 10)
        return support.receive(client)

    def fake_client(self, sock):
        addr = ('192.0.2.1', 1)
        self.server.sockets[addr] = sock
        self.server.buffers[addr] = prometheus.Buffer(split_chars='\n', end_chars='\r')

    def test_command(self):
        self.assertEqual(self.ask(self.connect(), b'e\rvalue=hello\n'), b'hello\r\n')

    def test_disconnect(self):
        first, second = self.connect(), self.connect()
        first.close()
        support.tick(self.server)
        self.assertEqual(len(self.server.sockets), 1)
        self.assertEqual(self.ask(second, b'e\rvalue=1\n'), b'1\r\n')

    def test_quit(self):
        first, second = self.connect(), self.connect()
        self.assertEqual(self.ask(first, b'quit\r\n'), b'')
        self.assertEqual(len(self.server.sockets), 1)
        self.assertEqual(self.ask(second, b'e\rvalue=1\n'), b'1\r\n')

    def test_reset_by_peer(self):
        support.reset(self.connect())
        support.tick(self.server)
        self.assertEqual(len(self.server.sockets), 0)

    def test_socket_is_closed_on_disconnect(self):
        sock = support.FakeSocket([b''])
        self.fake_client(sock)
        self.server.loop_tick()
        self.assertTrue(sock.closed)

    def test_aborted_connection_only_drops_that_client(self):
        # lwip reports ECONNABORTED (103) or ENOTCONN (107) as well as ECONNRESET
        for errno in (103, 107):
            sock = support.FakeSocket([OSError(errno)])
            self.fake_client(sock)
            with mock.patch('prometheus.is_micro', True):
                self.server.loop_tick()
            self.assertTrue(sock.closed)
            self.assertEqual(len(self.server.sockets), 0)

    def test_memory_error_is_not_hidden(self):
        self.fake_client(support.FakeSocket([MemoryError('memory allocation failed')]))
        with mock.patch('prometheus.is_micro', True), \
                mock.patch('prometheus.psocket.socket_error', Exception):
            with self.assertRaises(MemoryError):
                self.server.loop_tick()

    def test_reply_to_client_that_is_gone(self):
        self.fake_client(support.FakeSocket([b'e\rvalue=1\n'], send_error=OSError(104)))
        self.server.loop_tick()
        self.assertEqual(self.node.calls, ['1'])

    def test_failed_accept(self):
        for errno in (103, 113):
            with mock.patch.object(self.server, 'socket', support.FakeListener(OSError(errno, 'aborted'))):
                self.server.loop_tick()

    def test_arguments_longer_than_one_read(self):
        value = b'x' * 250
        client = self.connect()
        self.assertEqual(self.ask(client, b'e\rvalue=' + value + b'\n'), value + b'\r\n')
        self.assertEqual(self.ask(client, b'e\rvalue=1\n'), b'1\r\n')

    def test_multibyte_character_on_the_read_boundary(self):
        value = b'x' * 91 + b'\xc3\xa6'  # the two bytes end up in different recv(100) calls
        self.assertEqual(self.ask(self.connect(), b'e\rvalue=' + value + b'\n'), value + b'\r\n')

    def test_invalid_utf8(self):
        client = self.connect()
        self.assertEqual(self.ask(client, b'\xff\r\n'), b'')
        self.assertEqual(self.ask(client, b'e\rvalue=\xff\n'), b'')
        self.assertEqual(self.node.calls, [])
        self.assertEqual(self.ask(client, b'e\rvalue=1\n'), b'1\r\n')


class UdpMixin(object):
    server_class = None
    socketwrapper = None

    def setUp(self):
        self.node = support.Node()
        self.server = self.server_class(self.node, socketwrapper=self.socketwrapper)
        self.addr = support.start_server(self.server)
        self.addCleanup(support.stop_server, self.server)
        self.client = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.addCleanup(self.client.close)

    def ask(self, data):
        self.client.sendto(data, self.addr)
        support.tick(self.server)
        return support.receive(self.client)

    def test_command_with_arguments(self):
        self.assertEqual(self.ask(b'e\rvalue=hello\n'), b'hello\r\n')

    def test_non_string_reply(self):
        self.assertEqual(self.ask(b'i\r\n'), b'0\r\n')

    def test_invalid_utf8(self):
        self.assertEqual(self.ask(b'\xff\r\n'), b'')
        self.assertEqual(self.ask(b'e\rvalue=\xff\n'), b'')
        self.assertEqual(self.node.calls, [])
        self.assertEqual(self.ask(b'e\rvalue=1\n'), b'1\r\n')

    def test_reply_that_cannot_be_sent(self):
        with mock.patch.object(self.server, 'socket', support.FakeSocket(send_error=OSError(113))):
            self.server.reply('x', source=('192.0.2.1', 1))


class Udp(UdpMixin, unittest.TestCase):
    server_class = prometheus.server.socketserver.udp.UdpSocketServer


class UdpPoll(UdpMixin, unittest.TestCase):
    server_class = prometheus.server.socketserver.udppoll.UdpPollSocketServer
    socketwrapper = socket.socket  # the mockup wrapper has no working fileno, which poll needs


class JsonRest(unittest.TestCase):
    def setUp(self):
        self.node = support.Node()
        self.server = prometheus.server.socketserver.jsonrest.JsonRestServer(self.node)
        support.start_server(self.server)
        self.addCleanup(support.stop_server, self.server)

    def request(self, *incoming, **kwargs):
        sock = support.FakeSocket(incoming, **kwargs)
        with mock.patch.object(self.server, 'socket', support.FakeListener(sock)):
            self.server.loop_tick()
        self.assertTrue(sock.closed)
        return sock.sent

    def body(self, response):
        head, body = response.split(b'\r\n\r\n', 1)
        self.assertTrue(head.startswith(b'HTTP/1.1 200 OK\r\n'), head)
        return json.loads(body.decode('utf-8'))

    def test_get(self):
        self.assertEqual(self.body(self.request(b'GET /api/echo?value=x HTTP/1.1\r\n\r\n')), {'value': 'x'})

    def test_get_over_a_real_socket(self):
        addr = getattr(self.server.socket, '_sock', self.server.socket).getsockname()
        client = socket.create_connection(addr)
        self.addCleanup(client.close)
        client.sendall(b'GET /api/echo?value=x HTTP/1.1\r\n\r\n')
        support.tick(self.server)
        self.assertEqual(self.body(support.receive(client)), {'value': 'x'})

    def test_previous_request_is_not_replayed(self):
        self.request(b'GET /api/echo?value=first HTTP/1.1\r\n\r\n')
        # connection without any data, for instance a port scan
        self.assertTrue(self.request().startswith(b'HTTP/1.1 404'))
        self.assertTrue(self.request(b'').startswith(b'HTTP/1.1 404'))
        # and a request that stops where the previous one continues
        self.request(b'GET /api/e')
        self.assertEqual(self.node.calls, ['first'])

    def test_data_received_before_a_timeout_is_used(self):
        # MicroPython fills the buffer and then raises ETIMEDOUT when settimeout is used
        class TimeoutSocket(support.FakeSocket):
            def readinto(self, view):
                support.FakeSocket.readinto(self, view)
                raise OSError(110, 'ETIMEDOUT')

        sock = TimeoutSocket([b'GET /api/echo?value=x HTTP/1.1\r\n\r\n'])
        with mock.patch.object(self.server, 'socket', support.FakeListener(sock)):
            self.server.loop_tick()
        self.assertEqual(self.body(sock.sent), {'value': 'x'})

    def test_404_is_a_complete_response(self):
        response = self.request(b'GET /nosuchpath HTTP/1.1\r\n\r\n')
        self.assertTrue(response.startswith(b'HTTP/1.1 404 '))
        self.assertTrue(response.endswith(b'\r\n\r\n'))

    def test_os_command_is_not_followed_by_404(self):
        response = self.request(b'GET /pwd HTTP/1.1\r\n\r\n')
        self.assertIn(b'HTTP/1.1 200 OK', response)
        self.assertNotIn(b'404', response)

    def test_client_that_resets(self):
        self.request(OSError(104, 'ECONNRESET'))
        self.request(b'GET /api/echo HTTP/1.1\r\n\r\n', send_error=OSError(104, 'ECONNRESET'))
        self.request(b'GET /nosuchpath HTTP/1.1\r\n\r\n', send_error=OSError(104, 'ECONNRESET'))

    def test_response_larger_than_the_send_buffer(self):
        class SmallBufferSocket(support.FakeSocket):
            def send(self, data):
                return support.FakeSocket.send(self, data[:100])

        sock = SmallBufferSocket([b'GET /api/echo?value=' + b'x' * 400 + b' HTTP/1.1\r\n\r\n'])
        with mock.patch.object(self.server, 'socket', support.FakeListener(sock)):
            self.server.loop_tick()
        self.assertEqual(self.body(sock.sent), {'value': 'x' * 400})
        self.assertGreater(sock.timeout, 0)

    def test_failed_accept(self):
        for errno in (103, 113):
            with mock.patch.object(self.server, 'socket', support.FakeListener(OSError(errno, 'aborted'))):
                self.server.loop_tick()

    def test_invalid_utf8(self):
        self.assertTrue(self.request(b'GET /\xff HTTP/1.1\r\n\r\n').startswith(b'HTTP/1.1 404'))
        self.assertTrue(self.request(b'GET /api/echo?value=\xff HTTP/1.1\r\n\r\n').startswith(b'HTTP/1.1 404'))
        self.assertEqual(self.node.calls, [])

    def test_non_ascii_callback(self):
        response = self.request(b'GET /api/echo?callback=\xc3\xa6 HTTP/1.1\r\n\r\n')
        self.assertTrue(response.endswith(b'\xc3\xa6({"value": null})'))


class Console(unittest.TestCase):
    def test_reads_commands_and_survives_eof(self):
        server = prometheus.server.console.Console(support.Node())
        read_fd, write_fd = os.pipe()
        with os.fdopen(read_fd) as stdin, mock.patch('sys.stdin', stdin):
            os.write(write_fd, b'version\n')
            server.pre_loop()
            with mock.patch.object(server, 'reply') as reply:
                server.loop_tick()
                self.assertEqual(reply.call_count, 1)
                os.close(write_fd)
                server.poll_compat = mock.Mock()
                server.poll_compat.poll.return_value = [(0, prometheus.pollcompat.PollCompat.POLLIN)]
                server.loop_tick()
                self.assertEqual(reply.call_count, 1)


class LocalEvents(unittest.TestCase):
    def test_node_without_display(self):
        node = support.Node()
        node.ssd = None
        prometheus.server.localevents.LocalEvents(node).pre_loop()


if __name__ == '__main__':
    unittest.main()
