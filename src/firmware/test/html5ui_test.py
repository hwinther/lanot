#!/usr/bin/env python3
"""Opens src/gui/html5ui/index.html, unchanged, in Chromium with a simulated nodetest on 127.0.0.1:8080.

    python3 src/firmware/test/html5ui_test.py <nodetest_sim> <screenshot.png>

The page has that address in it. Every button is clicked, and what it shows is compared.
"""
import sys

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
    ('gi', 'ssd', 'text', 'Hello, big & small', 'Hello, big '),  # the page does not encode the &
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
        for entry in browser.get_log('browser'):
            print(entry['level'], entry['message'][:200])
        browser.quit()
        check('still running', device.process.poll(), None)
    print('%d checks passed, %d failed' % (client_test.checks - client_test.failures, client_test.failures))
    return 1 if client_test.failures else 0


if __name__ == '__main__':
    sys.exit(main())
