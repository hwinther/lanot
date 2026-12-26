#!/usr/bin/env python3
"""The images of a firmware release: which there are, and how they are signed and published. docs/firmware-release.md has the
whole way. Needs Python 3.8, `openssl` to sign, and for the owner's part `gh`.

In the workflow:
    release.py matrix                                      the images as JSON, for a job each
    release.py collect VERSION FOLDER                      check what the jobs have built, and write SHA256SUMS
    release.py sign-folder VERSION FOLDER OUTPUT --key KEY   sign the images in FOLDER, with a key without a password. No GitHub

The owner, with the reserve key, when the workflow has built the images and must not or cannot sign them:
    release.py draft v1.2.3                                make a draft of the release, with what the workflow has built
    release.py sign v1.2.3 --key KEY --public-key KEY.pub.pem   check the unsigned images, sign them, and put them in the draft
    release.py publish v1.2.3 --check                      check everything in the draft
    release.py publish v1.2.3                              the same, and publish. This cannot be undone

The private key is only given to openssl by name. This program does not read it.
"""
import argparse
import getpass
import hashlib
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ota_image  # noqa: E402

REPOSITORY = 'hwinther/lanot'
WORKFLOW = 'release.yml'
KEYS = pathlib.Path(__file__).resolve().parent.parent / 'keys'
TAG = re.compile(r'v\d+\.\d+\.\d+')

# Device, chip and board of every image in a release. The board profiles are in boards/
IMAGES = [
    ('nodetest', 'esp32', 'nodemcu-32s'),
    ('nodetest', 'esp32c6', 'esp32-c6-devkitc-1'),
    ('nodetest', 'esp32s31', 'esp32-s31-coreboard'),
    ('nodetest', 'esp8266', 'nodemcu-esp12e'),
    ('nodetest', 'esp8266', 'lolin-d1-mini'),
    ('nodetest', 'esp8266', 'lanot-pcb-rev-c'),
    ('bridge', 'esp32', 'nodemcu-32s'),
    ('bridge', 'esp32c6', 'esp32-c6-devkitc-1'),
    ('bridge', 'esp32s31', 'esp32-s31-coreboard'),
    ('room-sensor', 'esp32c6', 'xiao-esp32c6'),
    ('room-sensor', 'esp32c6', 'room-sensor-01a'),
]
CHIP_IDS = {'esp32': 0, 'esp32c6': 13, 'esp32s31': 32}  # esp_chip_id_t, in the header of the image

SUMS = 'SHA256SUMS'
SIGNED = '.ota.bin'         # what devices install. The hub takes every file with this ending
UNSIGNED = '.unsigned.bin'  # the same without a signature. The hub does not look at it
FULL = '.full.bin'          # everything, to write at offset 0 over USB

# Around the part of the notes that is for the owner. `publish` takes it out
NOTES_START, NOTES_END = '<!-- owner: start -->', '<!-- owner: end -->'


def fail(message):
    sys.exit('release.py: ' + message)


def name_of(image):
    return 'lanot-%s-%s-%s' % image


def public_keys(folder):
    return sorted(folder.glob('*.pub.pem'))


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write_sums(path, sums):
    path.write_text(''.join('%s  %s\n' % (sums[name], name) for name in sorted(sums)))


def read_sums(path):
    sums = {}
    for line in path.read_text().splitlines():
        match = re.fullmatch(r'([0-9a-f]{64})  ([A-Za-z0-9._-]+)', line)
        if not match or match[2] in sums:
            fail('%s is not a list of checksums' % path)
        sums[match[2]] = match[1]
    return sums


def check_payload(payload, image, version, keys):
    """That the application is what its name says, and knows a key that is in the repository."""
    device, chip, board = image
    project, built, is_esp8266 = ota_image.names_of(payload)
    expected = 'lanot-' + device + ('-esp8266' if chip == 'esp8266' else '')
    found = (project.decode('latin-1'), built.decode('latin-1'), ota_image.board_of(payload))
    if found != (expected, version, board):
        fail('%s: it says %s %s for %s' % ((name_of(image),) + found))
    if is_esp8266 != (chip == 'esp8266') or (not is_esp8266 and payload[12] | payload[13] << 8 != CHIP_IDS[chip]):
        fail('%s: it is for another chip' % name_of(image))
    if keys and not any(ota_image.read_public_key(key)[1:] in payload for key in keys):
        fail('%s: it has none of the public keys in %s, so it could never be updated' % (name_of(image), KEYS.name))


# In the workflow ------------------------------------------------------------------------------------------------------


def matrix(_):
    print(json.dumps([dict(zip(('device', 'target', 'board'), image)) for image in IMAGES]))


def collect(args):
    """The folder has everything that goes in the release. Files that no image needs, such as MicroPython, are only counted
    in the checksums."""
    keys = public_keys(args.keys)
    folder = args.folder
    for image in IMAGES:
        unsigned, full = folder / (name_of(image) + UNSIGNED), folder / (name_of(image) + FULL)
        for path in (unsigned, full):
            if not path.is_file():
                fail('%s is missing' % path.name)
        payload, trailer = ota_image.split(unsigned.read_bytes())
        if trailer is None:
            fail('%s has no trailer' % unsigned.name)
        check_payload(payload, image, args.version, keys)
        if payload not in full.read_bytes():
            fail('%s has another application than %s' % (full.name, unsigned.name))
        if not keys:
            unsigned.unlink()  # nobody could sign it
    expected = {name_of(image) for image in IMAGES}
    for path in folder.iterdir():
        if not path.is_file() or not re.fullmatch(r'[A-Za-z0-9._-]+', path.name) or path.name == SUMS or \
                path.name.endswith(SIGNED) or path.name.endswith((UNSIGNED, FULL)) and path.name.rsplit('.', 2)[0] not in expected:
            fail('%s does not belong here' % path.name)
    write_sums(folder / SUMS, {path.name: digest(path) for path in folder.iterdir()})
    print((folder / SUMS).read_text(), end='')


def public_key_of(private, keys, folder):
    """The file in the repository with the public half of a private key that has no password."""
    path = folder / 'public.pem'
    result = subprocess.run(['openssl', 'pkey', '-in', str(private), '-passin', 'pass:', '-pubout', '-out', str(path)],
                            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if result.returncode != 0:
        fail('openssl cannot read the private key. It has to be in PEM format, and without a password')
    own = ota_image.read_public_key(path)
    for key in keys:
        if ota_image.read_public_key(key) == own:
            return key
    fail('the private key belongs to none of the public keys in the repository: %s' % ', '.join(key.name for key in keys))


def sign_folder(args):
    """OUTPUT gets the signed images, and the checksums of the release: those of FOLDER with the signed images in place of the
    unsigned ones."""
    keys = public_keys(args.keys)
    if not keys:
        fail('there is no public key in %s, see the README there' % args.keys)
    if not args.key.is_file():
        fail('there is no %s' % args.key)
    sums = read_sums(args.folder / SUMS)
    with tempfile.TemporaryDirectory() as folder:
        folder = pathlib.Path(folder)
        public = public_key_of(args.key, keys, folder)
        signed = folder / 'signed'
        signed.mkdir()
        for image in IMAGES:
            unsigned = args.folder / (name_of(image) + UNSIGNED)
            if not unsigned.is_file() or unsigned.name not in sums:
                fail('%s is missing' % unsigned.name)
            if digest(unsigned) != sums[unsigned.name]:
                fail('%s does not have the checksum in %s' % (unsigned.name, SUMS))
            payload, _ = ota_image.split(unsigned.read_bytes())
            check_payload(payload, image, args.version, keys)
            path = signed / (name_of(image) + SIGNED)
            sign_image(payload, public, args.key, '', path, folder)
            check_signed(path, image, args.version, keys, sums)
            print('signed    %s, with %s' % (path.name, public.name))
        sums = {name: value for name, value in sums.items() if not name.endswith(UNSIGNED)}
        sums.update({path.name: digest(path) for path in signed.iterdir()})
        write_sums(signed / SUMS, sums)
        shutil.copytree(signed, args.output)  # all or nothing


# Signing --------------------------------------------------------------------------------------------------------------


def openssl_sign(key, password, data, folder):
    to_sign, signature = folder / 'to-sign', folder / 'signature'
    to_sign.write_bytes(data)
    result = subprocess.run(['openssl', 'dgst', '-sha256', '-sign', str(key), '-passin', 'stdin', '-out', str(signature),
                             str(to_sign)], input=password.encode() + b'\n')
    if result.returncode != 0:
        fail('openssl could not sign. Is it the right password?')
    return ota_image.raw_signature(signature.read_bytes())


def sign_image(payload, public, key, password, path, folder):
    key_id = ota_image.key_id_of(ota_image.read_public_key(public))
    header = ota_image.make_header(payload, ota_image.TYPES['app'], ota_image.ECDSA_P256_SHA256, key_id, 64)
    path.write_bytes(ota_image.join(payload, header, openssl_sign(key, password, header, folder)))


def check_signed(path, image, version, keys, sums):
    """Signed with a key in the repository, and apart from the signature the file that the workflow has built. Which key it was."""
    payload, key = ota_image.verify_image(path.read_bytes(), keys)
    check_payload(payload, image, version, keys)
    packed = ota_image.join(payload, ota_image.make_header(payload, ota_image.TYPES['app'], ota_image.NONE))
    if hashlib.sha256(packed).hexdigest() != sums[name_of(image) + UNSIGNED]:
        fail('%s is not what the workflow has built' % path.name)
    return key


# The owner ------------------------------------------------------------------------------------------------------------


def gh(*args):
    result = subprocess.run(['gh', *map(str, args)], stdout=subprocess.PIPE)
    if result.returncode != 0:
        fail('gh %s failed' % ' '.join(map(str, args[:2])))
    return result.stdout.decode()


def run_of(tag, repository):
    """The workflow run for a tag on main. It does not have to be successful: without the key in GitHub, or without the approval, its
    job `sign` fails. The artifacts are there as soon as the job `collect` has checked everything."""
    commit = gh('api', 'repos/%s/commits/%s' % (repository, tag), '--jq', '.sha').strip()
    if gh('api', 'repos/%s/compare/main...%s' % (repository, commit), '--jq', '.status').strip() not in ('identical', 'behind'):
        fail('the commit of %s is not on main' % tag)
    runs = json.loads(gh('run', 'list', '-R', repository, '--workflow', WORKFLOW, '--branch', tag, '--event', 'push',
                         '--json', 'databaseId,headSha', '--limit', 20))
    runs = [run['databaseId'] for run in runs if run['headSha'] == commit]
    if not runs:
        fail('there is no run of %s for %s at %s' % (WORKFLOW, tag, commit))
    print('%s is commit %s, built by https://github.com/%s/actions/runs/%s' % (tag, commit, repository, runs[0]))
    return runs[0]


def number_of(tag):
    return tuple(map(int, tag[1:].split('.')))


def notes(tag):
    """For the owner, at the top of a draft."""
    return '''{1}
## Before publishing

This is a draft. Nobody is offered anything until it is published, and then it cannot be changed. On your own machine, in
an up-to-date checkout of `main`:

- [ ] `src/firmware/tools/release.py sign {0} --key <private>/lanot-reserve.key.pem --public-key src/firmware/keys/lanot-reserve.pub.pem`
- [ ] Flash one `.full.bin` over USB and try it, or install one of the signed images on a device within reach
- [ ] `src/firmware/tools/release.py publish {0} --check`, and read the notes below
- [ ] `src/firmware/tools/release.py publish {0}`

Sign within 90 days of the build: the checksums of the workflow run are gone after that. To drop this version, delete the draft and
tag a higher one.

See docs/firmware-release.md. `publish` removes this part.
{2}

'''.format(tag, NOTES_START, NOTES_END)


def draft(args):
    if not TAG.fullmatch(args.tag):
        fail('%s is not a version like v1.2.3' % args.tag)
    releases = json.loads(gh('release', 'list', '-R', args.repository, '--limit', 1000, '--json', 'tagName,isDraft'))
    # GitHub allows several drafts for one tag, and the second would hide the first
    if args.tag in [release['tagName'] for release in releases]:
        fail('there is a release or a draft for %s already' % args.tag)
    run = run_of(args.tag, args.repository)
    with tempfile.TemporaryDirectory() as folder:
        folder = pathlib.Path(folder)
        files = folder / 'assets'
        gh('run', 'download', run, '-R', args.repository, '-n', 'assets', '-D', files)
        if read_sums(files / SUMS) != {path.name: digest(path) for path in files.iterdir() if path.name != SUMS}:
            fail('the files of the run do not have the checksums in %s' % SUMS)
        notes_file = folder / 'notes.md'
        notes_file.write_text(notes(args.tag))
        # Left to itself GitHub picks a tag to start the list of changes at, and the hub has tags here too
        older = [release['tagName'] for release in releases if not release['isDraft'] and TAG.fullmatch(release['tagName'])
                 and number_of(release['tagName']) < number_of(args.tag)]
        since = ['--notes-start-tag', max(older, key=number_of)] if older else []
        gh('release', 'create', args.tag, '-R', args.repository, '--draft', '--verify-tag', '--title', 'Release ' + args.tag,
           '--notes-file', notes_file, '--generate-notes', *since, *sorted(files.iterdir()))
    print('There is a draft for %s, with what to do next at the top of its notes' % args.tag)


class Draft:
    """The draft, and what the workflow run for its tag has made."""

    def __init__(self, args, folder):
        self.tag, self.repository, self.folder = args.tag, args.repository, folder
        if not TAG.fullmatch(self.tag):
            fail('%s is not a version like v1.2.3' % self.tag)
        self.keys = public_keys(args.keys)
        if not self.keys:
            fail('there is no public key in %s, see the README there' % args.keys)
        release = json.loads(gh('release', 'view', self.tag, '-R', self.repository, '--json', 'isDraft,body,assets'))
        if not release['isDraft']:
            fail('%s is published already, and cannot be changed' % self.tag)
        self.body = release['body']
        self.assets = {asset['name'] for asset in release['assets']}
        self.run_sums = self.sums_of_run()
        for image in IMAGES:
            for ending in (UNSIGNED, FULL):
                if name_of(image) + ending not in self.run_sums:
                    fail('the workflow run has no %s' % (name_of(image) + ending))

    def sums_of_run(self):
        """A draft can be changed by everyone who may write to the repository, the files of a run cannot."""
        folder = self.folder / 'run'
        gh('run', 'download', run_of(self.tag, self.repository), '-R', self.repository, '-n', 'checksums', '-D', folder)
        return read_sums(folder / SUMS)

    def download(self, names):
        folder = self.folder / 'draft'
        folder.mkdir(exist_ok=True)
        patterns = [part for name in sorted(names) for part in ('-p', name)]
        gh('release', 'download', self.tag, '-R', self.repository, '-D', folder, '--clobber', *patterns)
        for name in names:
            if not (folder / name).is_file():
                fail('%s could not be downloaded' % name)
        return folder

    def check_signed(self, path, image):
        return check_signed(path, image, self.tag, self.keys, self.run_sums)


def sign(args):
    if not args.key.is_file():
        fail('there is no %s' % args.key)
    with tempfile.TemporaryDirectory() as folder:
        folder = pathlib.Path(folder)
        draft = Draft(args, folder)
        # Normally all are unsigned. After an attempt that was cut off, some may be there only with their signature
        wanted = {}
        for image in IMAGES:
            name = name_of(image)
            wanted[image] = name + (UNSIGNED if name + UNSIGNED in draft.assets else SIGNED)
            if wanted[image] not in draft.assets:
                fail('the draft has neither %s nor %s' % (name + UNSIGNED, name + SIGNED))
        files = draft.download(set(wanted.values()))
        output = folder / 'signed'
        output.mkdir()
        public = args.public_key or (draft.keys[0] if len(draft.keys) == 1 else None)
        if public is None:
            fail('there are several public keys. Say which one belongs to the private key: --public-key <file>')
        if ota_image.read_public_key(public) not in [ota_image.read_public_key(key) for key in draft.keys]:
            fail('%s is not one of the keys in the repository' % public)
        payloads = {}
        for image, name in wanted.items():
            data = (files / name).read_bytes()
            if name.endswith(SIGNED):
                draft.check_signed(files / name, image)
            elif hashlib.sha256(data).hexdigest() != draft.run_sums[name]:
                fail('%s is not what the workflow has built' % name)
            payloads[image], _ = ota_image.split(data)
            check_payload(payloads[image], image, draft.tag, draft.keys)
        print('%d images are what the workflow has built' % len(payloads))

        password = getpass.getpass('Password of the private key (empty if it has none): ')
        for image, payload in payloads.items():
            path = output / (name_of(image) + SIGNED)
            sign_image(payload, public, args.key, password, path, folder)
            draft.check_signed(path, image)
            print('signed    %s' % path.name)

        sums = {name: value for name, value in draft.run_sums.items() if not name.endswith(UNSIGNED)}
        sums.update({path.name: digest(path) for path in output.iterdir()})
        write_sums(output / SUMS, sums)
        gh('release', 'upload', draft.tag, '-R', draft.repository, '--clobber', *sorted(output.iterdir()))
        # Last, so that another attempt finds everything it needs
        for image, name in wanted.items():
            if name.endswith(UNSIGNED):
                gh('release', 'delete-asset', draft.tag, name, '-R', draft.repository, '--yes')
    print('The draft has the signed images. Next: release.py publish %s --check' % draft.tag)


def publish(args):
    with tempfile.TemporaryDirectory() as folder:
        folder = pathlib.Path(folder)
        draft = Draft(args, folder)
        signed = {name_of(image) + SIGNED: image for image in IMAGES}
        others = {name for name in draft.run_sums if not name.endswith(UNSIGNED)}
        expected = others | set(signed) | {SUMS}
        if draft.assets != expected:
            for name in sorted(expected - draft.assets):
                print('missing        %s' % name, file=sys.stderr)
            for name in sorted(draft.assets - expected):
                print('does not belong %s' % name, file=sys.stderr)
            fail('the draft does not have the files of a release')
        files = draft.download(expected)
        for name, image in signed.items():
            key = draft.check_signed(files / name, image)
            print('ok  %s, signed with %s' % (name, key.name))
        for name in sorted(others):
            if digest(files / name) != draft.run_sums[name]:
                fail('%s is not what the workflow has built' % name)
        print('ok  %d other files, as the workflow has built them' % len(others))
        if read_sums(files / SUMS) != {name: digest(files / name) for name in expected - {SUMS}}:
            fail('%s is wrong. Run sign again' % SUMS)

        body = draft.body.replace('\r\n', '\n')
        start, end = body.find(NOTES_START), body.find(NOTES_END)
        if 0 <= start < end:
            body = body[:start] + body[end + len(NOTES_END):].lstrip('\n')
        elif start != end:
            fail('the notes have only one of %s and %s' % (NOTES_START, NOTES_END))
        # An older line that gets a fix does not become the latest one
        releases = json.loads(gh('release', 'list', '-R', draft.repository, '--exclude-drafts', '--limit', 1000, '--json', 'tagName'))
        numbers = [number_of(release['tagName']) for release in releases if TAG.fullmatch(release['tagName'])]
        latest = all(number < number_of(draft.tag) for number in numbers)
        print('\n%s\n' % body.strip())
        if args.check:
            print('Everything is there. Not published, because of --check')
            return
        print('Publishing %s%s. It cannot be changed afterwards, and hubs and devices will be offered it.'
              % (draft.tag, ' as the latest release' if latest else ''))
        if input('Type the version to go on: ').strip() != draft.tag:
            fail('not published')
        notes_file = folder / 'notes.md'
        notes_file.write_text(body)
        gh('release', 'edit', draft.tag, '-R', draft.repository, '--verify-tag', '--draft=false',
           '--latest=%s' % str(latest).lower(), '--notes-file', notes_file)
        print('Published: https://github.com/%s/releases/tag/%s' % (draft.repository, draft.tag))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command', required=True)
    commands.add_parser('matrix').set_defaults(run=matrix)
    sub = commands.add_parser('collect')
    sub.set_defaults(run=collect)
    sub.add_argument('version')
    sub.add_argument('folder', type=pathlib.Path)
    sub.add_argument('--keys', type=pathlib.Path, default=KEYS)
    sub = commands.add_parser('sign-folder')
    sub.set_defaults(run=sign_folder)
    sub.add_argument('version')
    sub.add_argument('folder', type=pathlib.Path)
    sub.add_argument('output', type=pathlib.Path, help='made by this')
    sub.add_argument('--key', type=pathlib.Path, required=True, help='the private key, for openssl. Without a password')
    sub.add_argument('--keys', type=pathlib.Path, default=KEYS, help='folder with the public keys')
    sub = commands.add_parser('draft')
    sub.set_defaults(run=draft)
    sub.add_argument('tag')
    sub.add_argument('-R', '--repository', default=REPOSITORY)
    for name, run in (('sign', sign), ('publish', publish)):
        sub = commands.add_parser(name)
        sub.set_defaults(run=run)
        sub.add_argument('tag')
        sub.add_argument('-R', '--repository', default=REPOSITORY)
        sub.add_argument('--keys', type=pathlib.Path, default=KEYS, help='folder with the public keys')
    commands.choices['sign'].add_argument('--key', type=pathlib.Path, required=True, help='the private key, for openssl')
    commands.choices['sign'].add_argument('--public-key', type=pathlib.Path, help='needed when there are several')
    commands.choices['publish'].add_argument('--check', action='store_true', help='do not publish')
    args = parser.parse_args()
    needed = {'draft': ['gh'], 'sign-folder': ['openssl'], 'sign': ['gh', 'openssl'], 'publish': ['gh', 'openssl']}
    for program in needed.get(args.command, []):
        if shutil.which(program) is None:
            fail('%s is not installed' % program)
    args.run(args)


if __name__ == '__main__':
    main()
