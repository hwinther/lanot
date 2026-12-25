#!/usr/bin/env python3
"""Opens src/gui/html5ui/index.html in Chromium with a simulated nodetest on 127.0.0.1:8080, and then with the HTTP server of
the MicroPython version there.

    python3 src/firmware/test/html5ui_test.py <nodetest_sim> <screenshot.png>

The page has that address in it. Every button is clicked, and what it shows is compared.
"""
import select
import socket
import subprocess
import sys
import time

from client_test import REPO, Device, check
import client_test

from selenium import webdriver
from selenium.webdriver.common.by import By
from selenium.webdriver.support.ui import WebDriverWait

PREFIX = '127001_'
# Node, method for the generic controls, text to send, what the page shows. The page writes "No value returned" for null.
FIELDS = [
    ('adc_', 'adc1', None, None, '1234'),
    ('dht11_', 'dht11', None, None, '23C 40%'),
    ('gi', 'ssd', 'text', 'Hello, big & small', 'Hello, big & small'),
    ('gi', 'ds1307', 'value', None, '2018-9-28T18:33:35Z'),
    ('gi', 'ccs811', 'value', None, '400 7'),
    ('gi', 'ads', 'read', None, '100 200 300 26400'),
    ('gi', 'bmp280', 'value', None, '25.080000 100656.000000 55.846825'),
    ('gi', 'hdc1080', 'value', None, '24.453125 50.000000'),
    ('gi', 'nano', 'digital_in', None, 'true'),
    ('gi', 'nano', 'infrain', None, "b'1' b'23' b'3210'"),
    ('gi', 'nano', 'digital_out', None, 'No value returned'),
    ('gi', 'dsb', 'value', None, '25.0625'),
    ('gi', 'max', 'text', 'Hi', 'Hi'),
    ('gi', 'neopixel', 'write', None, 'No value returned'),
]
# Text to send, what the page shows. The display takes 16 characters or so, but the answer has all of it
TEXTS = [
    ('a=b#c?d+e/f;%41 100% ??', None),
    ('bl\u00e5 b\u00e6r', None),
]
# The same for a MicroPython device, which does not decode anything. Not wanted, but the same as before the page encoded
MICROPYTHON_TEXTS = [
    ('Hello', None),
    ('100%', None),
    ('what?', None),
    ('a,b+c;d', None),
    ('Hello, big & small', 'Hello,%20big%20'),
]


def micropython_server():
    import usocket
    import prometheus
    from prometheus.server.socketserver import jsonrest

    class HttpSocket(usocket.socket):
        """The server reads a request once and does not wait for it."""

        def accept(self):
            sock, addr = usocket.socket.accept(self)
            select.select([sock._sock], [], [], 1)
            return sock, addr

    class Ssd(prometheus.Prometheus):
        @prometheus.Registry.register('Ssd', 't', str)
        def text(self, text='', **_kwargs):
            return text

    node = prometheus.Prometheus()
    node.register(prefix='ss', ssd=Ssd())
    jsonrest.JsonRestServer(node, HttpSocket).start(bind_host='127.0.0.1')


def send_texts(browser, name, texts):
    for text, expected in texts:
        field = browser.find_element(By.ID, 'gi_output_text%sssd' % PREFIX)
        browser.execute_script('arguments[0].value = ""', field)
        box = browser.find_element(By.ID, 'gi_input_text%sssd' % PREFIX)
        box.clear()
        box.send_keys(text)
        browser.execute_script('arguments[0].click()', browser.find_element(By.ID, 'btn_%sssd_text' % PREFIX))
        WebDriverWait(browser, 20).until(lambda _b: field.get_property('value') != '')
        check('%s, text %r' % (name, text), field.get_property('value'), text if expected is None else expected)


def test_micropython(browser):
    server = subprocess.Popen([sys.executable, __file__, '--micropython'], stdout=subprocess.DEVNULL)
    try:
        for _attempt in range(100):
            with socket.socket() as connection:
                if connection.connect_ex(('127.0.0.1', 8080)) == 0:
                    break
            time.sleep(0.1)
        browser.refresh()
        WebDriverWait(browser, 20).until(lambda b: b.find_elements(By.ID, 'btn_%sssd_text' % PREFIX))
        send_texts(browser, 'MicroPython', MICROPYTHON_TEXTS)
        check('MicroPython server still running', server.poll(), None)
    finally:
        server.kill()
        server.wait()


def main():
    options = webdriver.ChromeOptions()
    for argument in ('--headless=new', '--no-sandbox', '--disable-dev-shm-usage', '--window-size=1200,1900'):
        options.add_argument(argument)
    options.set_capability('goog:loggingPrefs', {'browser': 'ALL'})
    with Device(sys.argv[1], '127.0.0.1', ('enabled = false', 'enabled = true')) as device:
        browser = webdriver.Chrome(options=options, service=webdriver.ChromeService('/usr/bin/chromedriver'))
        wait = WebDriverWait(browser, 20)
        browser.get((REPO / 'src/gui/html5ui/index.html').as_uri())
        container = '[id="%scontainer"]' % PREFIX.rstrip('_')
        wait.until(lambda b: b.find_elements(By.CSS_SELECTOR, container + ' .version')
                   and b.find_elements(By.CSS_SELECTOR, container + ' .uname'))
        check('version', browser.find_element(By.CSS_SELECTOR, container + ' .version').text,
              'Version: v1.20.0-12-gabcdef0/v1.20.0-12-gabcdef0')
        print('controls:', [b.text for b in browser.find_elements(By.CSS_SELECTOR, container + ' button')])

        led = browser.find_element(By.ID, 'btn_%sblue_led' % PREFIX)
        check('led at the start', led.text, 'Blue led on')
        led.click()
        check('led after a click', led.text, 'Blue led off')
        browser.refresh()
        # The page asks for the state of the LED when it is loaded
        wait.until(lambda b: any(e.text == 'Blue led off' for e in b.find_elements(By.ID, 'btn_%sblue_led' % PREFIX)))
        check('led after reloading', True, True)
        wait.until(lambda b: len(b.find_elements(By.CSS_SELECTOR, container + ' .btngi')) > 10)

        for kind, node, method, text, expected in FIELDS:
            if kind == 'gi':
                button = 'btn_%s%s_%s' % (PREFIX, node, method)
                output = 'gi_output_%s%s%s' % (method, PREFIX, node)
            else:
                button = 'btn_%s%s' % (PREFIX, node)
                output = kind + PREFIX + node
            if text is not None:
                browser.find_element(By.ID, 'gi_input_%s%s%s' % (method, PREFIX, node)).send_keys(text)
            browser.execute_script('arguments[0].click()', browser.find_element(By.ID, button))
            field = browser.find_element(By.ID, output)
            wait.until(lambda _b: field.get_property('value') != '')
            check('%s %s' % (node, method or ''), field.get_property('value'), expected)
        browser.save_screenshot(sys.argv[2])
        send_texts(browser, 'nodetest', TEXTS)
        for entry in browser.get_log('browser'):
            print(entry['level'], entry['message'][:200])
        check('still running', device.process.poll(), None)
    test_micropython(browser)
    browser.quit()
    print('%d checks passed, %d failed' % (client_test.checks - client_test.failures, client_test.failures))
    return 1 if client_test.failures else 0


if __name__ == '__main__':
    sys.exit(micropython_server() if sys.argv[1:] == ['--micropython'] else main())
