# coding=utf-8
import prometheus
import prometheus.logging as logging
import onewire
import ds18x20
import time
import gc

__version__ = '0.1.3'
__author__ = 'Hans Christian Winther-Sorensen'

gc.collect()


class Ds18x20(prometheus.Prometheus):
    def __init__(self, pin=None, ow=None):
        """
        :type pin: machine.Pin
        """
        prometheus.Prometheus.__init__(self)
        if pin is None and ow is None:
            raise Exception('Missing pin or onewire')

        if ow is None:
            self.onewire = onewire.OneWire(pin)
        else:
            self.onewire = ow

        self.ds = ds18x20.DS18X20(self.onewire)
        self.roms = list()
        self.scan()

    def scan(self):
        try:
            self.roms = self.ds.scan()
        except onewire.OneWireError:
            self.roms = list()
        logging.notice('found devices: %s' % self.roms)

    @prometheus.Registry.register('Ds18x20', 'v', str)
    def value(self, **kwargs):
        try:
            self.ds.convert_temp()
        except onewire.OneWireError:
            # nothing on the bus answered
            return 'timeout'
        time.sleep_ms(750)
        temps = list()
        for rom in self.roms:
            try:
                temps.append(self.ds.read_temp(rom))
            except Exception:
                # OneWireError, or the plain Exception that ds18x20 raises for a CRC error
                pass
        lt = len(temps)
        if lt == 0:
            return 'timeout'
        elif lt == 1:
            return '%.4f' % temps[0]
        else:
            return ','.join(['%.4f' % x for x in temps])
