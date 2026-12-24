#!/usr/bin/env python3
"""Dump what the MicroPython drivers answer, as a golden file for golden_drivers_test.cpp.

The drivers in src/core/prometheus run on CPython with the real driver libraries (python_drivers/), on top of the fake
buses below. LanotPcb creates them, as on a device. The C++ test sets up the same devices, sends the same commands, and
compares the answers and what the devices were told.

    python3 src/firmware/test/dump_drivers.py            # rewrite the golden file
    python3 src/firmware/test/dump_drivers.py --check    # fail if it is out of date

Lines that set up a device, all numbers in hexadecimal:

    byte <address> <register> <data>     a device with registers of one byte
    wide <address> <register> <data>     a device with longer registers
    ads <4 values>                       what the four channels of the ADS1115 measure
    nano <data>                          what the Nano answers to the next read
    thermometers <rom>:<scratchpad> ...  what is on the 1-Wire line, without the checksums
    dht11 <data>, dht22 <data>           the five bytes of the sensor; nothing when it does not answer

`build` starts the drivers. `udp` and `http` are requests as in the other golden files, and a command that raises an
exception has no answer. The rest show what the devices got since the last time: `written <address>` over I2C, `spi`
between two edges of CS, and `pixels`. `registers <address> <register> <length>` reads registers back.

Not here: BMP280, because its library is not in the repository, and what #34 changes: arguments for the Nano,
Dht22.temperature, and checksum errors from a DS18x20. `infraout` with a device is not here either: CPython refuses to put
a str into bytes with %s.
"""
import builtins
import contextlib
import difflib
import io
import pathlib
import re
import sys
import types

import dump_golden  # also puts the framework and the mocks on the path

HERE = pathlib.Path(__file__).resolve().parent
REPO = HERE.parents[2]
GOLDEN = HERE / 'golden' / 'drivers.txt'
FONT = REPO / 'src/firmware/components/prometheus_drivers/src/font8x8.c'

import machine  # noqa: E402
import prometheus  # noqa: E402
import time  # noqa: E402

lines = []


# region Fake buses
class ByteDevice(object):
    def __init__(self):
        self.memory = bytearray(256)
        self.pointer = 0

    def write(self, data):
        self.pointer = data[0]
        for value in data[1:]:
            self.memory[self.pointer] = value
            self.pointer += 1

    def read(self, length):
        self.pointer += length
        return bytes(self.memory[self.pointer - length:self.pointer])


class WideDevice(object):
    def __init__(self):
        self.registers = {}
        self.pointer = 0

    def write(self, data):
        self.pointer = data[0]
        if len(data) > 1:
            self.registers[self.pointer] = bytes(data[1:])

    def read(self, length):
        return self.registers[self.pointer][:length]


class AdsDevice(WideDevice):
    channels = [0, 0, 0, 0]

    def write(self, data):
        WideDevice.write(self, data)
        if data[0] == 1 and len(data) == 3:
            self.registers[0] = self.channels[data[1] >> 4 & 3].to_bytes(2, 'big')


class NanoDevice(object):
    def __init__(self):
        self.answers = []

    def write(self, data):
        pass

    def read(self, length):
        return self.answers.pop(0)[:length]


class SinkDevice(object):
    def write(self, data):
        pass


DEVICES = {0x3c: SinkDevice(), 0x68: ByteDevice(), 0x5a: WideDevice(), 0x48: AdsDevice(), 0x08: NanoDevice(),
           0x40: WideDevice()}
WRITTEN = {address: [] for address in DEVICES}


class FakeI2C(object):
    def __init__(self, **_kwargs):
        pass

    def scan(self):
        return sorted(DEVICES)

    def writeto(self, address, data):
        WRITTEN[address].append(bytes(data))
        DEVICES[address].write(bytes(data))

    def writevto(self, address, parts):
        self.writeto(address, b''.join(bytes(part) for part in parts))

    def readfrom(self, address, length):
        return DEVICES[address].read(length)

    def writeto_mem(self, address, register, data):
        self.writeto(address, bytes([register]) + bytes(data))

    def readfrom_mem(self, address, register, length):
        DEVICES[address].write(bytes([register]))
        return DEVICES[address].read(length)

    def readfrom_mem_into(self, address, register, buffer):
        buffer[:] = self.readfrom_mem(address, register, len(buffer))


class FakeSpi(object):
    def __init__(self):
        self.frames = []
        self.frame = b''

    def select(self, level):
        if level and self.frame:
            self.frames.append(self.frame)
        self.frame = b''

    def write(self, data):
        self.frame += bytes(data)


SPI = FakeSpi()


class FakePin(machine.Pin):
    def init(self, *_args, **_kwargs):
        pass

    def __call__(self, value):
        SPI.select(value)  # only CS of the MAX7219 is used this way


def crc8(data):
    crc = 0
    for value in data:
        for bit in range(8):
            crc = crc >> 1 ^ (0x8c if (crc ^ value >> bit) & 1 else 0)
    return crc


def bits_of(data):
    return [value >> bit & 1 for value in data for bit in range(8)]


class FakeOneWire(types.ModuleType):
    """The C module _onewire, with thermometers behind it. The line is low when any device pulls it low."""
    devices = []

    def reset(self, _pin):
        self.active = list(self.devices)
        self.state = 'rom'
        self.bits = []
        return bool(self.devices)

    def writebyte(self, _pin, value):
        if self.state == 'rom':
            self.state = {0xf0: 'search', 0x55: 'match', 0xcc: 'function'}[value]
            self.bits = []
            self.index = self.phase = 0
        elif self.state == 'match':
            self.bits += bits_of([value])
            if len(self.bits) == 64:
                self.active = [device for device in self.active if bits_of(device[0]) == self.bits]
                self.state = 'function'
        elif self.state == 'function' and value == 0xbe:
            self.bits = [min(column) for column in zip(*(bits_of(device[1]) for device in self.active))]

    def writebit(self, _pin, bit):
        self.active = [device for device in self.active if bits_of(device[0])[self.index] == bit]
        self.index += 1

    def readbit(self, _pin):
        level = min([bits_of(device[0])[self.index] ^ self.phase for device in self.active] or [1])
        self.phase ^= 1
        return level

    def readbyte(self, _pin):
        bits = (self.bits[:8] + [1] * 8)[:8]
        self.bits = self.bits[8:]
        return sum(bit << index for index, bit in enumerate(bits))

    def crc8(self, data):
        return crc8(data)


ONEWIRE = FakeOneWire('_onewire')
DHT = {}
PIXELS = []


class FrameBuffer(object):
    """The parts of framebuf that the drivers use, with the font of the firmware: extmod/modframebuf.c."""

    def __init__(self, buffer, width, height, layout):
        self._buffer, self._width, self._height, self._layout = buffer, width, height, layout

    def fill(self, colour):
        self._buffer[:] = (b'\xff' if colour else b'\x00') * len(self._buffer)

    def pixel(self, x, y, colour):
        if self._layout == 'MONO_VLSB':
            index, bit = y // 8 * self._width + x, y % 8
        else:
            index, bit = (y * self._width + x) // 8, 7 - x % 8
        self._buffer[index] = self._buffer[index] & ~(1 << bit) | bool(colour) << bit

    def text(self, text, x0, y0, colour=1):
        for code in text.encode('utf-8'):
            for column in FONT_DATA[(code if 32 <= code <= 127 else 127) - 32]:
                for row in range(8):
                    if column >> row & 1 and 0 <= x0 < self._width and 0 <= y0 + row < self._height:
                        self.pixel(x0, y0 + row, colour)
                x0 += 1

    hline = vline = line = rect = fill_rect = scroll = blit = None


FONT_DATA = [[int(value, 16) for value in re.findall(r'0x([0-9a-f]{2})', line)]
             for line in FONT.read_text(encoding='ascii').splitlines() if line.startswith('    {0x')]
assert len(FONT_DATA) == 96


def install():
    sys.path.insert(0, str(HERE / 'python_drivers'))
    sys.path.insert(0, str(REPO / 'tools/hdc1080'))
    framebuf = types.ModuleType('framebuf')
    framebuf.FrameBuffer, framebuf.MONO_VLSB, framebuf.MONO_HLSB = FrameBuffer, 'MONO_VLSB', 'MONO_HLSB'
    micropython = types.ModuleType('micropython')
    micropython.const = builtins.const = lambda value: value
    utime = types.ModuleType('utime')
    time.sleep = time.sleep_ms = utime.sleep_ms = lambda _duration: None
    sys.modules.update(framebuf=framebuf, micropython=micropython, utime=utime, _onewire=ONEWIRE)
    machine.I2C, machine.Pin = FakeI2C, FakePin

    def dht_readinto(pin, buffer):
        if DHT[pin.pin] is None:
            raise OSError(110, 'ETIMEDOUT')
        buffer[:] = DHT[pin.pin]

    def bitstream(_pin, _kind, _timing, buffer):
        PIXELS.append(bytes(buffer))
    machine.dht_readinto, machine.bitstream = dht_readinto, bitstream
# endregion


# region Devices, in the state that the C++ test sets up from the same line
def set_byte(address, register, data):
    lines.append('byte %02x %02x %s' % (address, register, data))
    data = bytes.fromhex(data)
    DEVICES[address].memory[register:register + len(data)] = data


def set_wide(address, register, data):
    lines.append('wide %02x %02x %s' % (address, register, data))
    DEVICES[address].registers[register] = bytes.fromhex(data)


def set_ads(*values):
    lines.append('ads ' + ' '.join('%04x' % value for value in values))
    DEVICES[0x48].channels = values


def set_nano(*answers):
    for answer in answers:
        lines.append('nano ' + answer.hex())
        DEVICES[0x08].answers.append(answer)


def set_thermometers(*devices):
    lines.append('thermometers ' + ' '.join(devices))
    ONEWIRE.devices = []
    for device in devices:
        rom, scratchpad = (bytes.fromhex(part) for part in device.split(':'))
        ONEWIRE.devices.append((rom + bytes([crc8(rom)]), scratchpad + bytes([crc8(scratchpad)])))


def set_dht(name, data=''):
    lines.append(('%s %s' % (name, data)).rstrip())
    DHT[{'dht11': 12, 'dht22': 13}[name]] = bytes.fromhex(data) if data else None
# endregion


class Requests(object):
    def __init__(self, node):
        self.udp_server = dump_golden.udp.UdpSocketServer(node, socketwrapper=dump_golden.FakeSocket)
        self.udp_server.pre_loop()
        self.json_server = dump_golden.jsonrest.JsonRestServer(node, socketwrapper=dump_golden.FakeSocket)
        self.json_server.pre_loop()

    def udp(self, command, args=None):
        request = command + b'\r' + (args or b'') + b'\n'
        self.udp_server.socket.incoming.append(request)
        self.udp_server.socket.sent = b''
        try:
            self.udp_server.loop_tick()
        except Exception as error:  # what the driver raised; it ends the server on a device
            print('%r: %r' % (request, error))
        lines.append('udp ' + dump_golden.escape(request))
        lines.append(('  < ' + dump_golden.escape(self.udp_server.socket.sent)).rstrip())

    def http(self, target):
        client = dump_golden.FakeSocket()
        client.incoming.append(b'GET /' + target.encode('utf-8') + b' HTTP/1.1\r\nHost: test\r\n\r\n')
        self.json_server.socket.incoming.append(client)
        self.json_server.loop_tick()
        head, _, body = client.sent.partition(b'\r\n\r\n')
        lines.append('http ' + dump_golden.escape(target))
        lines.append('  < ' + dump_golden.escape(head.split(b' ')[1] + b' ' + body))


def result(name, chunks):
    lines.append(name)
    lines.append(('  < ' + ' '.join(chunk.hex() for chunk in chunks)).rstrip())
    del chunks[:]


def written(address):
    result('written %02x' % address, WRITTEN[address])


def registers(address, register, length):
    result('registers %02x %02x %x' % (address, register, length), [DEVICES[address].memory[register:register + length]])


def dump():
    set_byte(0x68, 0x00, '35580312110911')
    set_wide(0x5a, 0x20, '81')
    set_wide(0x5a, 0x00, '10')
    set_wide(0x40, 0x00, '6400')
    set_wide(0x40, 0x01, '8000')
    set_wide(0x40, 0xff, '1050')
    set_ads(0, 0, 0, 0)
    roms = ('28ff641e0f2a03', '28ff641e0f2a83', '10c8a10102080a')
    set_thermometers(roms[0] + ':9101ffff7fff0c10', roms[1] + ':5efeffff7fff0210', roms[2] + ':aa00ffffffff0c10')
    set_dht('dht11', '2800170544')
    set_dht('dht22', '019100fe90')

    import prometheus.device
    import prometheus.dht22

    class Drivers(prometheus.Prometheus):
        def __init__(self):
            prometheus.Prometheus.__init__(self)
            prometheus.device.LanotPcb(
                self, i2c=machine.I2C(), ow=prometheus.device.onewire.OneWire(machine.Pin(5)), dhtpin=machine.Pin(12),
                spi=SPI, enable_spi_max7219=True, neopixel_pin=machine.Pin(2), neopixel_amount=3)
            self.register(prefix='e', dht22=prometheus.dht22.Dht22(machine.Pin(13)))

    node = Drivers()
    dump_golden.patch_platform()
    lines.append('build')
    request = Requests(node)
    udp, http = request.udp, request.http

    written(0x3c)
    udp(b'sst')
    written(0x3c)
    # partly outside on every side, beyond the line, and characters that are not in the font
    for args in (b'text=Hello&x=5&y=10', b'text=ab cd&x=-3&y=-5', b'text=0123456789ABCDEFGHIJ&x=100&y=60',
                 b'text=\xc3\xa6~\x7f&x=8&y=33', b'text=gone&x=500&y=-500'):
        udp(b'sst', args)
        written(0x3c)
    http('api/ssd/text?text=a"b&x=1')
    written(0x3c)
    udp(b'sst', b'text=a&x=left')
    written(0x3c)

    udp(b'dsv')
    udp(b'dsv', b'value=now')
    udp(b'dsv', b'value=2018-09-28T18:33:35Z')
    registers(0x68, 0, 7)
    udp(b'dsv', b'value=2024-1-2T3:4:5Z')
    registers(0x68, 0, 7)
    udp(b'dsv', b'value=2024-xx-02T03:04:05Z')
    udp(b'dsv', b'value=T Z')
    udp(b'dsv', b'value=2024-13-01T00:00:00Z')
    registers(0x68, 0, 7)
    set_byte(0x68, 0x00, '80595923311299')  # the clock is stopped
    http('api/ds1307/value')

    udp(b'ccv')
    http('api/ccs811/value')
    set_wide(0x5a, 0x02, '0190002a')
    set_wide(0x5a, 0x00, '98')
    udp(b'ccv')
    http('api/ccs811/value')

    set_ads(0x0000, 0x7fff, 0x8000, 0xffff)
    WRITTEN[0x48].clear()
    udp(b'adv')
    for channel in (b'0', b'1', b'2', b'3', b'4', b'-1', b'x'):
        udp(b'adv', b'channel=' + channel)
    http('api/ads/read?channel=2')
    written(0x48)

    for temperature, humidity in (('6400', '8000'), ('0000', '0000'), ('fffc', 'fffc'), ('5a3c', '6eb8')):
        set_wide(0x40, 0x00, temperature)
        set_wide(0x40, 0x01, humidity)
        udp(b'hdv')
    http('api/hdc1080/value')

    WRITTEN[0x08].clear()
    udp(b'nado')
    set_nano(b'\x01')
    udp(b'nadi')
    set_nano(b'\x00')
    udp(b'nadi')
    set_nano(b'\xff')
    udp(b'nadi')
    set_nano(b'\x01')
    http('api/nano/digital_in')
    set_nano(b'NEC ff 20')
    udp(b'naii')
    set_nano(b'\xff' * 9, b"1 2'\\ \n\xff\xff")
    udp(b'naii')
    set_nano(b'\xff' * 9, b'\x00' * 9)
    udp(b'naii')
    udp(b'naio')
    written(0x08)

    udp(b'sv')
    set_thermometers(roms[0] + ':0000ffff7fff1010', roms[1] + ':f8ffffff7fff0810', roms[2] + ':cfffffffffff0110')
    udp(b'sv')
    http('api/dsb/value')

    for command in (b'dt', b'dh', b'dv', b'dt', b'dh'):
        udp(command)
    http('api/dht11/value')
    http('api/dht11/temperature')
    set_dht('dht11')
    for command in (b'dv', b'dt', b'dm', b'dh'):
        udp(command)
    set_dht('dht11', '1e00140032')
    for command in (b'dm', b'dt', b'dh', b'dv'):
        udp(command)
    set_dht('dht11', '1e00150032')  # wrong checksum
    for command in (b'dv', b'dt', b'dm', b'dh'):
        udp(command)

    # values where a double shows no rounding error, which a device with its shorter floats has in other places
    for data in ('019100fa8c', '028a800511', '0000000000'):
        set_dht('dht22', data)
        udp(b'ev')
        udp(b'eh')
    http('api/dht22/humidity')
    set_dht('dht22')
    udp(b'ev')

    result('spi', SPI.frames)
    udp(b'mat')
    udp(b'mat', b'text=Hi!&x=2&y=1')
    udp(b'mat', b'text=1234567&x=-4&y=0&value=0')
    result('spi', SPI.frames)
    udp(b'mab')
    for value in (b'15', b'16', b'-1', b'x'):
        udp(b'mab', b'value=' + value)
    http('api/max/brightness?value=7')
    result('spi', SPI.frames)

    del PIXELS[:]
    udp(b'psp')
    udp(b'psp', b'pixel=2&r=1&g=2&b=3')
    udp(b'ps', b'pixel=1&r=255&g=128&b=64')
    result('pixels', PIXELS)
    udp(b'pwr')
    http('api/neopixel/set_pixel?pixel=0&r=9')
    result('pixels', PIXELS)
    for args in (b'pixel=3&r=1', b'pixel=x', b'pixel=0&r=256', b'pixel=-1&g=7'):
        udp(b'psp', args)
        udp(b'pwr')
        result('pixels', PIXELS)


def main():
    log = io.StringIO()
    with contextlib.redirect_stdout(log):
        install()
        dump()
    text = '\n'.join(lines) + '\n'
    if '--check' not in sys.argv[1:]:
        GOLDEN.write_text(text, encoding='ascii', newline='\n')
        print('wrote %s (%d lines)' % (GOLDEN.relative_to(REPO), len(lines)))
        return 0
    current = GOLDEN.read_text(encoding='ascii') if GOLDEN.exists() else ''
    if current == text:
        print('drivers.txt is up to date')
        return 0
    sys.stdout.writelines(line[:200].rstrip('\n') + '\n' for line in difflib.unified_diff(
        current.splitlines(True), text.splitlines(True), 'golden/drivers.txt', 'python implementation'))
    return 1


if __name__ == '__main__':
    sys.exit(main())
