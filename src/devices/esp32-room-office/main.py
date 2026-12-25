# import test02
import machine
import network
import time
import esp32
import espnow
import prometheus.pgc as gc
import prometheus.logging as logging

gc.collect()


def td():
    import prometheus.tftpd
    import prometheus.pnetwork
    prometheus.pnetwork.init_network()
    prometheus.tftpd.tftpd()


def wifi_reset():
    sta = network.WLAN(network.WLAN.IF_STA)
    sta.active(False)
    ap = network.WLAN(network.WLAN.IF_AP)
    ap.active(False)
    sta.active(True)
    while not sta.active():
        time.sleep(0.1)
    sta.disconnect()   # For ESP8266
    while sta.isconnected():
        time.sleep(0.1)
    return sta, ap


class DelayedSender:
    delay_time: int = None
    last_send: int = None

    def __init__(self, delay_time: int):
        self.delay_time = delay_time
        self.last_send = -100

    def send(self, peer_addr: bytes, data: bytes):
        t = int(time.time())
        if t - self.last_send > self.delay_time:
            self.last_send = t
            print('Passed %d time, sending %s' % (self.delay_time, data))
            send_esp_now(peer_addr, data)
            return True
        return False


# node = test02.Test02()
gc.collect()
logging.debug(gc.mem_free())

print('disabling wifi and enabling ESPNow')
sta, ap = wifi_reset()
WIFI_CHANNEL = 1
sta.config(channel=WIFI_CHANNEL)
peer = b'0\xae\xa4\x1c\xb5\x8c'
e = espnow.ESPNow()
e.active(True)
e.add_peer(peer)


def send_esp_now(peer_addr: bytes, data: bytes):
    sta.active(True)
    sta.config(channel=WIFI_CHANNEL)
    print('Sending data to peer...')
    if not e.send(peer_addr, data):
        print('Send failed!')
    else:
        print('Send success!')


class Sensor:
    pin: machine.Pin = None
    room: str = None
    state: bool = None
    previous_state: bool = None
    changed: bool = None

    def __init__(self, pin: machine.Pin, room: str, irq_trigger: int):
        self.pin = pin
        self.room = room
        self.state = pin.value()
        self.set_irq(irq_trigger)

    def value(self):
        return self.pin.value()

    def callback(self, pin: machine.Pin):
        self.previous_state = self.state
        self.state = pin.value()
        if self.previous_state != self.state:
            print('set changed in cb')
            self.changed = True
        else:
            print('cb with no change')

    def set_irq(self, irq_trigger: int):
        print('set irq for door pin to trigger on %s' % ('IRQ_FALLING' if self.state else 'IRQ_RISING'))
        self.pin.irq(trigger=irq_trigger, handler=self.callback)

    def handle(self):
        if not self.changed:
            return False

        self.changed = False

        print('%s state: %d old: %d' % (self, self.state, self.previous_state))
        self.state_changed(self.state)

        return True

    def state_changed(self, new_state: bool):
        print('state_change called on Sensor - missing implementation')


class DoorSensor(Sensor):
    light_sleep_ext0_enabled: bool = None
    door_open_sender: DelayedSender = None

    def __init__(self, pin: machine.Pin, room: str, light_sleep_ext0_enabled=False):
        super().__init__(pin, room, irq_trigger=machine.Pin.IRQ_FALLING | machine.Pin.IRQ_RISING)

        self.light_sleep_ext0_enabled = light_sleep_ext0_enabled
        self.door_open_sender = DelayedSender(delay_time=10)

        if light_sleep_ext0_enabled:
            self.update_ext0()

    def update_ext0(self):
        print('set wake_on_ext0 pin for door pin state %s to %s' % (self.state,
                                                                    'WAKEUP_ALL_LOW' if self.state
                                                                    else 'WAKEUP_ANY_HIGH'))

        if self.state:
            esp32.wake_on_ext0(self.pin, esp32.WAKEUP_ALL_LOW)
        else:
            esp32.wake_on_ext0(self.pin, esp32.WAKEUP_ANY_HIGH)

    def state_changed(self, new_state: bool):
        if new_state:
            # door closed (switch closed)
            self.door_open_sender.send(peer, b'%s_door_closed' % self.room)
        else:
            # door open (switch open)
            self.door_open_sender.send(peer, b'%s_door_open' % self.room)

        if self.light_sleep_ext0_enabled:
            self.update_ext0()


class InfraredSensor(Sensor):
    light_sleep_ext1_enabled: bool = None
    infrared_activity_sender: DelayedSender = None

    def __init__(self, pin, room: str, light_sleep_ext1_enabled=False):
        super().__init__(pin, room, irq_trigger=machine.Pin.IRQ_FALLING | machine.Pin.IRQ_RISING)

        self.light_sleep_ext1_enabled = light_sleep_ext1_enabled
        self.infrared_activity_sender = DelayedSender(delay_time=10)

        # TODO: implement ext1 support via a concurrent list where each implementation can opt in/out over time
        # wake_on_ext1_pins = [infrared_sensor_pin, light_switch_pin]
        # esp32.wake_on_ext1(wake_on_ext1_pins, esp32.WAKEUP_ANY_HIGH)

    def state_changed(self, new_state: bool):
        if new_state:
            self.infrared_activity_sender.send(peer, b'%s_infra_on' % self.room)
        else:
            self.infrared_activity_sender.send(peer, b'%s_infra_off' % self.room)


class SwitchSensor(Sensor):
    switch_id: int = None
    light_sleep_ext1_enabled: bool = None
    switch_activated_sender: DelayedSender = None

    def __init__(self, pin, room: str, switch_id=0, light_sleep_ext1_enabled=False):
        super().__init__(pin, room, irq_trigger=machine.Pin.IRQ_FALLING | machine.Pin.IRQ_RISING)

        self.switch_id = switch_id
        self.switch_name = '' if switch_id == 0 else '%s' % switch_id
        self.light_sleep_ext1_enabled = light_sleep_ext1_enabled
        self.switch_activated_sender = DelayedSender(delay_time=3)

        # TODO: implement ext1 support via a concurrent list where each implementation can opt in/out over time
        # wake_on_ext1_pins = [infrared_sensor_pin, light_switch_pin]
        # esp32.wake_on_ext1(wake_on_ext1_pins, esp32.WAKEUP_ANY_HIGH)

    def state_changed(self, new_state: bool):
        if new_state:
            self.switch_activated_sender.send(peer, b'%s_switch%s_on' % (self.room, self.switch_name))
        else:
            self.switch_activated_sender.send(peer, b'%s_switch%s_off' % (self.room, self.switch_name))


device_room = 'office'
ping_sender = DelayedSender(delay_time=60)
door_sensor = DoorSensor(machine.Pin(32, machine.Pin.IN, machine.Pin.PULL_DOWN), device_room, False)
infrared_sensor = InfraredSensor(machine.Pin(33, machine.Pin.IN, machine.Pin.PULL_DOWN), device_room, False)
light_switch_sensor = SwitchSensor(machine.Pin(27, machine.Pin.IN, machine.Pin.PULL_DOWN), device_room, False)
send_esp_now(peer, b'init %s' % device_room)

while True:
    if ping_sender.send(peer, b'ping'):
        print('States: d %d ir %d sw %d' % (door_sensor.value(),
                                            infrared_sensor.value(),
                                            light_switch_sensor.value()))

    sensor_activity = False

    if door_sensor.handle():
        sensor_activity = True

    if infrared_sensor.handle():
        sensor_activity = True

    if light_switch_sensor.handle():
        sensor_activity = True

    if not sensor_activity:
        # If we get here the sensor is LOW – nothing else to do.
        print('Sleep - States: d %d ir %d sw %d' % (door_sensor.value(),
                                                    infrared_sensor.value(),
                                                    light_switch_sensor.value()))
        # time.sleep_ms(100)
        # machine.lightsleep(60 * 1000)

        time.sleep_ms(10000)  # Temporary to separate lightsleep issues from state logic
