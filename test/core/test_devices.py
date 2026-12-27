# coding=utf-8
import json
import os
import tempfile
import unittest
from unittest import mock
import support
import dht
import machine
import network
import onewire
import prometheus.device
import prometheus.dht22
import prometheus.nodedata
import prometheus.pds18x20
import prometheus.pnano
import prometheus.pnetwork
import prometheus.tftpd


class Dht22(unittest.TestCase):
    def test_temperature(self):
        with mock.patch.object(dht.DHT22, 'temperature', return_value=21.5):
            self.assertEqual(prometheus.dht22.Dht22(machine.Pin(1)).temperature(), 21.5)


class Ds18x20(unittest.TestCase):
    def setUp(self):
        # the mockup class is not an exception
        class OneWireError(Exception):
            pass

        patcher = mock.patch.object(onewire, 'OneWireError', OneWireError)
        patcher.start()
        self.addCleanup(patcher.stop)
        self.sensor = prometheus.pds18x20.Ds18x20(pin=machine.Pin(1))
        self.sensor.roms = [b'1', b'2']
        self.sensor.ds = mock.Mock()
        patcher = mock.patch('time.sleep_ms')
        patcher.start()
        self.addCleanup(patcher.stop)

    def test_value(self):
        self.sensor.ds.read_temp.side_effect = [1, 2]
        self.assertEqual(self.sensor.value(), '1.0000,2.0000')

    def test_no_device_on_the_bus(self):
        self.sensor.ds.convert_temp.side_effect = onewire.OneWireError()
        self.assertEqual(self.sensor.value(), 'timeout')

    def test_crc_error(self):
        # ds18x20.py raises a plain Exception
        self.sensor.ds.read_temp.side_effect = [Exception('CRC error'), 2]
        self.assertEqual(self.sensor.value(), '2.0000')


class Nano(unittest.TestCase):
    def setUp(self):
        self.i2c = mock.Mock()
        self.i2c.readfrom.return_value = b'\x01'
        self.nano = prometheus.pnano.NanoI2C(self.i2c)

    def test_arguments_from_the_network_are_strings(self):
        self.nano.digital_out(pin='5', value='0')
        self.i2c.writeto.assert_called_with(8, b'DO 5 0')
        self.assertTrue(self.nano.digital_in(pin='5'))
        self.i2c.writeto.assert_called_with(8, b'DI 5')

    def test_invalid_pin(self):
        with self.assertRaises(ValueError):
            self.nano.digital_in(pin='12')


class Rescan(unittest.TestCase):
    def test_arguments_are_accepted(self):
        with mock.patch.object(prometheus.device.LanotPcb, 'scan_i2c') as scan:
            prometheus.device.Esp8266Pcb().rescan(callback='x')
            self.assertEqual(scan.call_count, 1)


class AccessPoint(unittest.TestCase):
    def start_ap(self):
        interface = mock.Mock()
        interface.config.side_effect = lambda name=None, **kwargs: {'essid': 'default', 'mac': b'123456'}.get(name)
        interface.ifconfig.return_value = ('192.0.2.1', '', '', '')
        with mock.patch.object(prometheus.pnetwork, 'ap_if', interface), \
                mock.patch.object(prometheus.pnetwork, 'sta_if', mock.Mock()):
            prometheus.pnetwork.ap_mode()
        return [call[1]['authmode'] for call in interface.config.call_args_list if 'authmode' in call[1]]

    def test_port_without_wpa3(self):
        # like esp8266
        self.assertFalse(hasattr(network, 'AUTH_WPA2_WPA3_PSK'))
        self.assertEqual(self.start_ap(), [network.AUTH_WPA_WPA2_PSK])

    def test_port_with_wpa3(self):
        with mock.patch.object(network, 'AUTH_WPA2_WPA3_PSK', 7, create=True):
            self.assertEqual(self.start_ap(), [7])


class Tftpd(unittest.TestCase):
    SEPARATOR = b'\x00\x01\x02\x03'

    def serve(self, *clients):
        listener = support.FakeListener(*clients)
        with mock.patch('prometheus.tftpd.socket.socket', return_value=listener):
            prometheus.tftpd.tftpd(timeout=1)
        return listener

    def test_upload(self):
        content = b'\xff\r\nprint("quit")\n'
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, 'a.py')
            upload = support.FakeSocket([path.encode('utf-8') + self.SEPARATOR + content, b''])
            quit_ = support.FakeSocket([b'quit\r\n', b''])
            after = support.FakeSocket([b''])
            listener = self.serve(upload, quit_, after)
            with open(path, 'rb') as uploaded:
                self.assertEqual(uploaded.read(), content)
        # quit inside a file is content, quit on its own ends the listener
        self.assertTrue(upload.closed)
        self.assertTrue(quit_.closed)
        self.assertEqual(listener.clients, [after])


class NodeData(unittest.TestCase):
    def test_packet_is_written_as_json(self):
        cwd = os.getcwd()
        self.addCleanup(os.chdir, cwd)
        with tempfile.TemporaryDirectory() as folder:
            os.chdir(folder)
            packet = prometheus.BufferPacket(b'node\tsensor\t21', b'')
            prometheus.nodedata.Server.handle_packet(('192.0.2.1', 1), packet)
            files = os.listdir(os.path.join('data', 'node'))
            with open(os.path.join('data', 'node', files[0])) as data:
                record = json.loads(data.read())
            os.chdir(cwd)
        self.assertEqual((record['node'], record['sensor'], record['value']), ('node', 'sensor', '21'))


if __name__ == '__main__':
    unittest.main()
