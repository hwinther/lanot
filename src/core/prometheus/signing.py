# coding=utf-8
"""Signed commands for the C/C++ firmware, see docs/command-authentication.md. Works on MicroPython as well, which has no hmac."""
import binascii
import hashlib


def to_bytes(value):
    return value if isinstance(value, bytes) else value.encode('utf-8')


def parse_key(key):
    """
    :param key: the 64 hex digits, as str or bytes
    :return: bytes
    """
    key = to_bytes(key).strip()
    if len(key) != 64:
        raise ValueError('a device key has 64 hex digits')
    return binascii.unhexlify(key)


def hmac_sha256(key, message):
    """key: at most 64 bytes"""
    key = bytearray(key) + bytearray(64 - len(key))
    inner = hashlib.sha256(bytes(bytearray(b ^ 0x36 for b in key)) + message).digest()
    return hashlib.sha256(bytes(bytearray(b ^ 0x5c for b in key)) + inner).digest()


def netstring(value):
    value = to_bytes(value)
    return str(len(value)).encode('utf-8') + b':' + value + b','


def sign_command(key, device_id, command, args, number):
    """
    :param key: bytes
    :param args: dict, with str or bytes
    :return: args with _n and _mac
    """
    signed = dict(args)
    signed['_n'] = str(number)
    message = netstring('lanot1') + netstring(device_id) + netstring(command)
    for name in sorted(signed):
        message += netstring(name) + netstring(signed[name])
    signed['_mac'] = binascii.hexlify(hmac_sha256(key, message)).decode('utf-8')
    return signed
