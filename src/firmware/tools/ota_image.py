#!/usr/bin/env python3
"""Packs files for installation over the network: adds the trailer described in
src/firmware/components/prometheus_ota/FORMAT.md. Needs nothing but Python 3.8.

    ota_image.py pack IN OUT                              without a signature; the firmware build runs this
    ota_image.py show FILE                                print the trailer and check the checksum
    ota_image.py public-key KEY.pub.pem                   a public key as CONFIG_LANOT_OTA_PUBLIC_KEYS wants it

Signing takes three steps, because this program never reads a private key:

    ota_image.py prepare IN KEY.pub.pem TO_SIGN           write the 64 bytes that have to be signed
    openssl dgst -sha256 -sign KEY.pem -out SIG TO_SIGN
    ota_image.py attach IN TO_SIGN SIG OUT

IN may be packed already; its old trailer is then replaced.
"""
import argparse
import base64
import hashlib
import pathlib
import struct
import sys

MAGIC = b'LANOTIMG'
END_MAGIC = b'LNTE'
VERSION = 1
TYPES = {'app': 1, 'module': 2}
NONE = 0
ECDSA_P256_SHA256 = 1
ALGORITHMS = {NONE: 'none', ECDSA_P256_SHA256: 'ecdsa-p256-sha256'}
HEADER = struct.Struct('<8sBBBBI32s8sH6s')
FOOTER = struct.Struct('<I8s4s')
# SubjectPublicKeyInfo of an uncompressed P-256 key, up to the key itself
P256_PREFIX = bytes.fromhex('3059301306072a8648ce3d020106082a8648ce3d030107034200')


def fail(message):
    sys.exit('ota_image.py: ' + message)


def split(data):
    """The payload and the trailer, which is None if there is none."""
    if data[-4:] != END_MAGIC or len(data) < HEADER.size + FOOTER.size:
        return data, None
    length = FOOTER.unpack(data[-FOOTER.size:])[0]
    if not HEADER.size + FOOTER.size <= length <= len(data):
        fail('broken trailer')
    return data[:-length], data[-length:]


def make_header(payload, payload_type, algorithm, key_id=bytes(8), signature_length=0):
    if payload_type == TYPES['app'] and (payload[:1] != b'\xe9' or len(payload) % 16 != 0):
        fail('this is not a firmware image')
    if not payload:
        fail('the file is empty')
    return HEADER.pack(MAGIC, VERSION, payload_type, algorithm, 0, len(payload), hashlib.sha256(payload).digest(),
                       key_id, signature_length, bytes(6))


def join(payload, header, signature=b''):
    signature += bytes(-len(signature) % 16)
    length = len(header) + len(signature) + FOOTER.size
    return payload + header + signature + FOOTER.pack(length, bytes(8), END_MAGIC)


def read_public_key(path):
    text = pathlib.Path(path).read_text('ascii', 'replace')
    if 'PRIVATE KEY' in text:
        fail('%s is a private key. This program only takes the public one' % path)
    body = ''.join(line for line in text.splitlines() if line and not line.startswith('-----'))
    try:
        der = base64.b64decode(body, validate=True)
    except ValueError:
        der = b''
    if len(der) != len(P256_PREFIX) + 65 or not der.startswith(P256_PREFIX) or der[len(P256_PREFIX)] != 4:
        fail('%s is not an uncompressed P-256 public key in PEM format' % path)
    return der[len(P256_PREFIX):]


def key_id_of(key):
    return hashlib.sha256(key).digest()[:8]


def raw_signature(der):
    """r and s with 32 bytes each, from the DER that OpenSSL writes."""
    def integer(offset):
        if der[offset] != 0x02 or der[offset + 1] > 33:
            raise ValueError
        end = offset + 2 + der[offset + 1]
        return int.from_bytes(der[offset + 2:end], 'big').to_bytes(32, 'big'), end
    try:
        if der[0] != 0x30 or der[1] != len(der) - 2:
            raise ValueError
        r, offset = integer(2)
        s, offset = integer(offset)
        if offset != len(der):
            raise ValueError
    except (IndexError, ValueError, OverflowError):
        fail('this is not an ECDSA P-256 signature made by openssl')
    return r + s


def pack(args):
    payload, _ = split(args.input.read_bytes())
    args.output.write_bytes(join(payload, make_header(payload, TYPES[args.type], NONE)))


def prepare(args):
    payload, _ = split(args.input.read_bytes())
    key = read_public_key(args.key)
    args.to_sign.write_bytes(make_header(payload, TYPES[args.type], ECDSA_P256_SHA256, key_id_of(key), 64))


def attach(args):
    payload, _ = split(args.input.read_bytes())
    header = args.to_sign.read_bytes()
    if len(header) != HEADER.size or header[:8] != MAGIC:
        fail('%s was not written by prepare' % args.to_sign)
    _, _, payload_type, _, _, length, digest, _, _, _ = HEADER.unpack(header)
    if length != len(payload) or digest != hashlib.sha256(payload).digest():
        fail('%s was prepared for another file' % args.to_sign)
    args.output.write_bytes(join(payload, header, raw_signature(args.signature.read_bytes())))


def show(args):
    payload, trailer = split(args.file.read_bytes())
    if trailer is None:
        fail('no trailer')
    magic, version, payload_type, algorithm, _, length, digest, key_id, signature_length, _ = \
        HEADER.unpack(trailer[:HEADER.size])
    if magic != MAGIC or version != VERSION:
        fail('unknown format')
    print('type       %s' % {number: name for name, number in TYPES.items()}.get(payload_type, payload_type))
    print('algorithm  %s' % ALGORITHMS.get(algorithm, algorithm))
    print('length     %d' % length)
    print('sha256     %s' % digest.hex())
    if algorithm != NONE:
        print('key id     %s' % key_id.hex())
        print('signature  %d bytes, not checked here' % signature_length)
    if length != len(payload) or digest != hashlib.sha256(payload).digest():
        fail('the contents do not match the trailer')


def public_key(args):
    key = read_public_key(args.key)
    print(key.hex())
    print('key id %s' % key_id_of(key).hex(), file=sys.stderr)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command', required=True)

    def command(name, run, *names):
        sub = commands.add_parser(name)
        sub.set_defaults(run=run)
        for argument in names:
            sub.add_argument(argument, type=pathlib.Path)
        return sub

    for sub in (command('pack', pack, 'input', 'output'), command('prepare', prepare, 'input', 'key', 'to_sign')):
        sub.add_argument('--type', choices=TYPES, default='app')
    command('attach', attach, 'input', 'to_sign', 'signature', 'output')
    command('show', show, 'file')
    command('public-key', public_key, 'key')
    args = parser.parse_args()
    args.run(args)


if __name__ == '__main__':
    main()
