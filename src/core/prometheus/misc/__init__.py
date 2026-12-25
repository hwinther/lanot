# coding=utf-8
import gc
from prometheus import Prometheus, Registry
import prometheus.logging as logging

gc.collect()


class InputOutputProxy(Prometheus):
    def __init__(self, send, recv):
        # Could pass on send, recv method refs an template inherit self to be able to issubclassof check these
        Prometheus.__init__(self)
        self.send = send
        self.recv = recv
        # POST_INIT

    # cut

    # noinspection PyPep8Naming
    @Registry.register('CLASS_NAME', 'VALUE')
    def METHOD_NAME(self, **kwargs):
        self.send(b'VALUE', **kwargs)

    # noinspection PyPep8Naming
    @Registry.register('CLASS_NAME', 'VALUE', str)
    def METHOD_NAME_OUT(self, **kwargs):
        self.send(b'VALUE', **kwargs)
        # TODO: determine output size declaratively in source?
        return self.recv()


class CommandRefused(Exception):
    pass


class RemoteTemplate(Prometheus):
    device_key = None

    def __init__(self):
        Prometheus.__init__(self)

    def send(self, data, **kwargs):
        logging.notice('send: %s' % repr(data))

    def recv(self, buffersize=None):
        logging.notice('recv buffersize=%s' % buffersize)
        return None

    def cap(self):
        self.send(b'cap')
        data = self.recv(100)
        logging.notice('cap: %s' % repr(data))
        return data

    def uname(self):
        self.send(b'uname')
        data = self.recv(100)
        logging.notice('uname: %s' % repr(data))
        return data

    def version(self):
        self.send(b'version')
        data = self.recv(100)
        logging.notice('version: %s' % repr(data))
        return data

    def sysinfo(self):
        self.send(b'sysinfo')
        data = self.recv(100)
        logging.notice('sysinfo: %s' % repr(data))
        return data

    def set_device_key(self, key):
        """
        For a device with the C/C++ firmware that has a key. die() and reset() are signed from then on.
        :param key: 64 hex digits, from a file or the environment and not from the source code
        """
        import prometheus.signing
        self.device_key = prometheus.signing.parse_key(key)

    def signed(self, command, **kwargs):
        """
        Sends a command with a signature and returns the answer. Raises CommandRefused if the device does not take it.
        :param command: bytes, the short name such as b'os'
        """
        import prometheus.signing
        if self.device_key is None:
            raise ValueError('set_device_key() comes first')
        self.send(b'auth')
        answer = self.recv(100)
        parts = answer.split(b' ') if isinstance(answer, bytes) else []
        if len(parts) != 4 or parts[0] != b'lanot1':
            raise CommandRefused('the device does not know signed commands: %s' % repr(answer))
        self.send(command, **prometheus.signing.sign_command(self.device_key, parts[1], command, kwargs, int(parts[2]) + 1))
        answer = self.recv(100)
        if isinstance(answer, bytes) and answer.startswith(b'Refused: '):
            raise CommandRefused(answer.decode('utf-8'))
        return answer

    def die(self):
        if self.device_key is not None:
            return self.signed(b'die')
        self.send(b'die')

    def reset(self):
        if self.device_key is not None:
            return self.signed(b'reset')
        self.send(b'reset')

    def tftpd(self):
        self.send(b'tftpd')

    def resolve_response(self, data):
        value = data

        if isinstance(data, bytes) and data.find(b'.') == -1 and data.find(b' ') == -1 and data.find(b'(') == -1 or \
           isinstance(data, str) and data.find('.') == -1 and data.find(' ') == -1 and data.find('(') == -1:
            try:
                value = eval(data)
            except NameError:
                # NameError: name 'test' is not defined
                # TODO: this means that single word evaluations of local scope can be performed
                value = data
            except SyntaxError:
                value = data

        if isinstance(value, str):
            value = value.encode('utf-8')
        return value
