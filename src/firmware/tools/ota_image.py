#!/usr/bin/env python3
"""Packs files for installation over the network: adds the trailer described in
src/firmware/components/prometheus_ota/FORMAT.md. Needs nothing but Python 3.8, and openssl for verify.

    ota_image.py pack IN OUT                              without a signature; the firmware build runs this
    ota_image.py show FILE                                print the trailer and the board, and check the checksum
    ota_image.py verify FILE KEY.pub.pem...               check the signature too, with openssl. One of the keys has to fit
    ota_image.py public-key KEY.pub.pem                   a public key as LANOT_OTA_PUBLIC_KEYS in the build has it

Signing takes three steps, because this program never reads a private key:

    ota_image.py prepare IN KEY.pub.pem TO_SIGN           write the bytes that have to be signed
    openssl dgst -sha256 -sign KEY.pem -out SIG TO_SIGN
    ota_image.py attach IN TO_SIGN SIG OUT

If OUT of attach is a folder, the file in it is named after the image: <project>-<board>.ota.bin.

IN may be packed already; its old trailer is then replaced. The board profile comes from a record that the build puts in
the image, and an image without one is refused. An image for ESP8266 gets the third version of the trailer, which also has
the project, the version and the board from the image in it.
"""
import argparse
import base64
import hashlib
import pathlib
import re
import struct
import subprocess
import sys
import tempfile

MAGIC = b'LANOTIMG'
END_MAGIC = b'LNTE'
VERSION = 1
NAMED_VERSION = 3
TYPES = {'app': 1, 'module': 2}
NONE = 0
ECDSA_P256_SHA256 = 1
ALGORITHMS = {NONE: 'none', ECDSA_P256_SHA256: 'ecdsa-p256-sha256'}
HEADER = struct.Struct('<8sBBBBI32s8sH6s')
NAMES = struct.Struct('<32s32s32s')  # behind the header in version 3: project, version and board
FOOTER = struct.Struct('<I8s4s')
# Up to the project name in esp_app_desc_t: the magic word, secure version, reserved, version, project
APP_DESCRIPTION = struct.Struct('<II8s32s32s')
APP_MAGIC = 0xabcd5432
# BoardRecord in prometheus_ota/board.hpp
BOARD_MAGIC = b'LANOTBRD'
BOARD_NAME = re.compile(rb'([A-Za-z0-9._-]{1,23})\0+')
# What a device can put in order, as in update_rules.cpp
RELEASE = re.compile(r'v?\d{1,9}\.\d{1,9}\.\d{1,9}(-\d{1,9}-g[0-9a-f]+)?(-dirty)?')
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


def board_of(payload):
    """The board profile that an app image was built for."""
    parts = payload.split(BOARD_MAGIC)
    if len(parts) == 1:
        fail('the image does not say which board it is for. Was it built before images did?')
    name = BOARD_NAME.fullmatch(parts[1][:32])
    if len(parts) != 2 or len(parts[1]) < 32 or not name:
        fail('cannot tell which board the image is for')
    return name[1].decode()


def names_of(payload):
    """Project and version of an app image, and whether it is for ESP8266. The other chips have the description at offset
    32, behind the larger header of their images; on ESP8266 it is at the start of the segment with the constants."""
    magic = struct.pack('<I', APP_MAGIC)

    def names(start):
        _, _, _, version, project = APP_DESCRIPTION.unpack_from(payload, start)
        return project.split(b'\0')[0], version.split(b'\0')[0]

    if payload[32:36] == magic and len(payload) >= 32 + APP_DESCRIPTION.size:
        return (*names(32), False)
    if payload[:1] != b'\xe9' or len(payload) < 16:
        fail('this is not a firmware image')
    offset = 8
    for _ in range(payload[1]):
        if offset + 8 > len(payload):
            break
        length = struct.unpack_from('<I', payload, offset + 4)[0]
        offset += 8
        for start in range(offset, offset + 32, 4):
            if payload[start:start + 4] == magic and start + APP_DESCRIPTION.size <= len(payload):
                return (*names(start), True)
        offset += length
    return b'', b'', False


def make_header(payload, payload_type, algorithm, key_id=bytes(8), signature_length=0):
    """Everything that is signed."""
    if not payload:
        fail('the file is empty')
    named = False
    if payload_type == TYPES['app']:
        if payload[:1] != b'\xe9' or len(payload) % 16 != 0:
            fail('this is not a firmware image')
        board = board_of(payload)
        project, version, named = names_of(payload)
    header = HEADER.pack(MAGIC, NAMED_VERSION if named else VERSION, payload_type, algorithm, 0, len(payload),
                         hashlib.sha256(payload).digest(), key_id, signature_length, bytes(6))
    if named:
        if not project or not RELEASE.fullmatch(version.decode('latin-1')):
            fail('no device would take the version "%s": it has to come from a tag like v1.2.3'
                 % version.decode('latin-1'))
        header += NAMES.pack(project, version, board.encode())
    return header


def header_size(data):
    return HEADER.size + (NAMES.size if data[8:9] == bytes([NAMED_VERSION]) else 0)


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


def der_signature(raw):
    """The other way round, for OpenSSL."""
    def integer(data):
        data = data.lstrip(b'\0') or b'\0'
        if data[0] & 0x80:
            data = b'\0' + data
        return bytes([0x02, len(data)]) + data
    body = integer(raw[:32]) + integer(raw[32:])
    return bytes([0x30, len(body)]) + body


def verify_image(data, key_files):
    """The payload of a file that is signed with one of the keys, and which one that is. Anything else ends the program."""
    payload, trailer = split(data)
    if trailer is None:
        fail('no trailer')
    size = header_size(trailer)
    if len(trailer) != size + 64 + FOOTER.size:
        fail('not signed' if trailer[10:11] == bytes([NONE]) else 'unknown format')
    header, signature = trailer[:size], trailer[size:size + 64]
    magic, version, payload_type, algorithm, _, length, digest, key_id, signature_length, _ = \
        HEADER.unpack(header[:HEADER.size])
    if magic != MAGIC or version not in (VERSION, NAMED_VERSION) or algorithm != ECDSA_P256_SHA256 or signature_length != 64:
        fail('not signed' if magic == MAGIC and algorithm == NONE else 'unknown format')
    if length != len(payload) or digest != hashlib.sha256(payload).digest():
        fail('the contents do not match the trailer')
    # Also the zeros, and that the names are those in the image
    if payload_type not in TYPES.values() or header != make_header(payload, payload_type, algorithm, key_id, 64):
        fail('the trailer does not describe this file')
    for path in key_files:
        if key_id_of(read_public_key(path)) != key_id:
            continue
        with tempfile.TemporaryDirectory() as folder:
            signed, signature_file = pathlib.Path(folder, 'signed'), pathlib.Path(folder, 'signature')
            signed.write_bytes(header)
            signature_file.write_bytes(der_signature(signature))
            result = subprocess.run(['openssl', 'dgst', '-sha256', '-verify', str(path), '-signature', str(signature_file),
                                     str(signed)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if result.returncode != 0:
            fail('the signature is wrong')
        return payload, path
    fail('signed with another key, %s' % key_id.hex())


def verify(args):
    payload, path = verify_image(args.file.read_bytes(), args.keys)
    print('signed with %s' % path)
    if not any(read_public_key(key)[1:] in payload for key in args.keys):
        print('ota_image.py: WARNING: this image has none of the keys in it', file=sys.stderr)


def pack(args):
    payload, _ = split(args.input.read_bytes())
    args.output.write_bytes(join(payload, make_header(payload, TYPES[args.type], NONE)))


def prepare(args):
    payload, _ = split(args.input.read_bytes())
    key = read_public_key(args.key)
    header = make_header(payload, TYPES[args.type], ECDSA_P256_SHA256, key_id_of(key), 64)
    args.to_sign.write_bytes(header)
    if len(header) > HEADER.size:
        print('project %s, version %s, board %s'
              % tuple(name.rstrip(b'\0').decode() for name in NAMES.unpack(header[HEADER.size:])))
        # The firmware has its keys as they are, so they can be found
        if key[1:] not in payload:
            print('ota_image.py: WARNING: this image does not know the key it is signed with. A device that runs it can '
                  'only be updated with another key, or over USB', file=sys.stderr)
    elif args.type == 'app':
        print('board %s' % board_of(payload))


def attach(args):
    payload, _ = split(args.input.read_bytes())
    header = args.to_sign.read_bytes()
    if header[:8] != MAGIC or len(header) != header_size(header):
        fail('%s was not written by prepare' % args.to_sign)
    _, _, payload_type, _, _, length, digest, _, _, _ = HEADER.unpack(header[:HEADER.size])
    if length != len(payload) or digest != hashlib.sha256(payload).digest():
        fail('%s was prepared for another file' % args.to_sign)
    output = args.output
    if output.is_dir():
        project = names_of(payload)[0].decode('latin-1') if payload_type == TYPES['app'] else ''
        if not re.fullmatch(r'[A-Za-z0-9._-]+', project):
            fail('this file has no name of its own, so OUT cannot be a folder')
        output = output / ('%s-%s.ota.bin' % (project, board_of(payload)))
    output.write_bytes(join(payload, header, raw_signature(args.signature.read_bytes())))
    print(output)


def show(args):
    payload, trailer = split(args.file.read_bytes())
    if trailer is None:
        fail('no trailer')
    magic, version, payload_type, algorithm, _, length, digest, key_id, signature_length, _ = \
        HEADER.unpack(trailer[:HEADER.size])
    if magic != MAGIC or version not in (VERSION, NAMED_VERSION) or len(trailer) < header_size(trailer) + FOOTER.size:
        fail('unknown format')
    print('type       %s' % {number: name for name, number in TYPES.items()}.get(payload_type, payload_type))
    if version == NAMED_VERSION:
        names = NAMES.unpack(trailer[HEADER.size:HEADER.size + NAMES.size])
        print('project    %s\nversion    %s\nboard      %s'
              % tuple(name.rstrip(b'\0').decode('ascii', 'replace') for name in names))
    elif payload_type == TYPES['app']:
        # Not in this version of the trailer. Images from before the record are still around, so this one is no reason to stop
        print('board      %s' % (board_of(payload) if BOARD_MAGIC in payload else 'unknown'))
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
    command('verify', verify, 'file').add_argument('keys', type=pathlib.Path, nargs='+', metavar='key')
    command('public-key', public_key, 'key')
    args = parser.parse_args()
    args.run(args)


if __name__ == '__main__':
    main()
