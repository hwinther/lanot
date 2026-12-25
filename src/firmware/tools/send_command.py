#!/usr/bin/env python3
"""Signs a command with the key of a device and sends it over HTTP. See docs/command-authentication.md.

    send_command.py --key-file <file> <address>[:port] <command> [<name>=<value> ...]
    send_command.py --key-file nodetest.key 192.0.2.10 reset

The file has the key as 64 hex digits. The command is the short one, such as `os`; /schema/v2 of the device lists them.
Prints the answer, and exits with 1 if the device refused the command.
"""
import argparse
import hashlib
import hmac
import json
import pathlib
import sys
import urllib.error
import urllib.parse
import urllib.request


def sign(key, device, command, args):
    """The MAC of a command. args: names and values as str, with `_n` and without `_mac`; None for a value without =."""
    def part(text):
        data = text.encode()
        return b'%d:%s,' % (len(data), data)
    message = part('lanot1') + part(device) + part(command)
    for name in sorted(args, key=str.encode):
        message += part(name) + (b'-,' if args[name] is None else part(args[name]))
    return hmac.new(key, message, hashlib.sha256).hexdigest()


def request(address, command, args):
    """The status and the value that the device answers."""
    query = '&'.join(name + '=' + urllib.parse.quote(value, safe='') for name, value in args.items())
    url = 'http://%s/%s%s' % (address, command, '?' + query if query else '')
    # Not through a proxy from the environment, which would see the command
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    try:
        with opener.open(url, timeout=15) as response:
            status, body = response.status, response.read()
    except urllib.error.HTTPError as error:
        status, body = error.code, error.read()
    return status, json.loads(body)['value'] if body else None


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--key-file', required=True, type=pathlib.Path)
    parser.add_argument('address')
    parser.add_argument('command')
    parser.add_argument('args', nargs='*', metavar='name=value')
    options = parser.parse_args()
    try:
        key = bytes.fromhex(options.key_file.read_text().strip())
    except ValueError:
        key = b''
    if len(key) != 32:
        sys.exit('%s does not have 64 hex digits' % options.key_file)
    address = options.address if ':' in options.address else options.address + ':8080'
    args = {}
    for text in options.args:
        name, equals, value = text.partition('=')
        if not equals:
            parser.error('%s is not name=value' % text)
        args[name] = value

    status, answer = request(address, 'auth', {})
    if status != 200:
        sys.exit('the device does not know signed commands: status %d for auth' % status)
    scheme, device, number, state = answer.split(' ')
    if scheme != 'lanot1':
        sys.exit('this program does not know the scheme %s' % scheme)
    if state != 'key':
        print('the device says that it has no key (%s)' % state, file=sys.stderr)
    args['_n'] = str(int(number) + 1)
    args['_mac'] = sign(key, device, options.command, args)
    status, answer = request(address, options.command, args)
    print(answer if status in (200, 403) else 'status %d' % status)
    return 0 if status == 200 else 1


if __name__ == '__main__':
    sys.exit(main())
