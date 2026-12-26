#!/usr/bin/env python3
"""A whole release with tools/release.py: images as the workflow makes them, signing them in a folder as the workflow does, and
the way of the owner: a draft, signing and publishing. Instead of GitHub there is a program `gh` that keeps the release in a folder. The keys exist for the duration of this test.

    release_test.py                      with small made-up images
    release_test.py FOLDER KEY           with the images in FOLDER, built with KEY.pub.pem and signed with KEY.pem
"""
import json
import os
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile

TOOLS = pathlib.Path(__file__).resolve().parent.parent / 'tools'
sys.dont_write_bytecode = True
sys.path.insert(0, str(TOOLS))
import ota_image  # noqa: E402
import release  # noqa: E402

TAG = 'v0.3.0'
COMMIT = 'c0ffee' + 34 * '0'

# state.json has the release, files/ its assets, run/ the artifact `checksums` and assets/ the other one. Every call that changes something is logged
GH = r'''#!/usr/bin/env python3
import fnmatch, json, os, pathlib, shutil, sys
root = pathlib.Path(os.environ['FAKE_GH'])
state = json.loads((root / 'state.json').read_text())
args = sys.argv[1:]
def option(*names):
    return [args[i + 1] for i, arg in enumerate(args) if arg in names]
def stop(text):
    sys.exit('gh: ' + text)
def changing():
    if not state['isDraft']:
        stop('HTTP 422: Cannot change an immutable release')
    state['log'].append(args)
    (root / 'state.json').write_text(json.dumps(state))
if args[0] != 'api' and option('-R') != ['someone/firmware']:
    stop('which repository?')
command = args[:2]
if command == ['release', 'view']:
    assets = [{'name': path.name} for path in (root / 'files').iterdir()]
    print(json.dumps({'isDraft': state['isDraft'], 'body': state['body'], 'assets': assets}))
elif command == ['release', 'list']:
    drafts = [] if '--exclude-drafts' in args else state['drafts']
    print(json.dumps([{'tagName': tag, 'isDraft': tag in drafts} for tag in state['published'] + drafts]))
elif command == ['release', 'create']:
    assert '--draft' in args and '--verify-tag' in args and '--generate-notes' in args
    (root / 'files').mkdir()
    for name in args[args.index('--notes-start-tag') + 2:]:
        shutil.copy(name, root / 'files')
    body = pathlib.Path(option('--notes-file')[0]).read_text() + "## What's Changed\n* a change\n"
    state.update(isDraft=True, drafts=[args[2]], since=option('--notes-start-tag')[0], body=body)
    (root / 'state.json').write_text(json.dumps(state))
elif command == ['release', 'download']:
    for path in (root / 'files').iterdir():
        if any(fnmatch.fnmatch(path.name, pattern) for pattern in option('-p')):
            shutil.copy(path, option('-D')[0])
elif command == ['release', 'upload']:
    changing()
    for name in args[args.index('--clobber') + 1:]:
        shutil.copy(name, root / 'files')
        if state.get('stop_after') == pathlib.Path(name).name:
            stop('connection lost')
elif command == ['release', 'delete-asset']:
    assert '--yes' in args
    changing()
    (root / 'files' / args[3]).unlink()
elif command == ['release', 'edit']:
    changing()
    assert '--draft=false' in args and '--verify-tag' in args
    state.update(isDraft=False, latest='--latest=true' in args, body=pathlib.Path(option('--notes-file')[0]).read_text())
    (root / 'state.json').write_text(json.dumps(state))
elif command == ['run', 'list']:
    assert option('--event') == ['push'] and option('--workflow') == ['release.yml']
    print(json.dumps([{'databaseId': 6, 'headSha': 'another'}, {'databaseId': 7, 'headSha': state['run_commit']}]))
elif command == ['run', 'download']:
    assert args[2] == '7' and option('-n')[0] in ('checksums', 'assets')
    shutil.copytree(root / ('run' if option('-n') == ['checksums'] else 'assets'), option('-D')[0])
elif args[0] == 'api':
    assert args[1].startswith('repos/someone/firmware/')
    print(state['on_main'] if '/compare/main...' in args[1] else state['commit'])
else:
    stop('unknown command')
'''


def make_image(image, version, key, board=None):
    """Like an application, but small, with the public key in it."""
    device, chip, own_board = image
    project = 'lanot-' + device + ('-esp8266' if chip == 'esp8266' else '')
    constants = struct.pack('<II8s32s32s', ota_image.APP_MAGIC, 0, b'', version.encode(), project.encode()) + bytes(176)
    constants += struct.pack('<8s32s', ota_image.BOARD_MAGIC, (board or own_board).encode()) + key + bytes(3) + os.urandom(64).replace(b'L', b'l')
    if chip == 'esp8266':
        constants = bytes(8) + constants
        data = struct.pack('<BBBBI', 0xe9, 1, 2, 0x40, 0x40210010)
    else:
        data = struct.pack('<BBBBIB3sH10s', 0xe9, 1, 2, 0x20, 0x40080000, 0xee, b'', release.CHIP_IDS[chip], b'')
    constants += bytes(-len(constants) % 4)
    data += struct.pack('<II', 0x3f400020, len(constants)) + constants
    return data + bytes(-len(data) % 16)


def openssl(*args):
    subprocess.run(['openssl', *map(str, args)], check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)


class World:
    def __init__(self, folder, built=None, key=None):
        self.folder, self.key = folder, key or folder / 'one'
        self.gh, self.keys = folder / 'gh', folder / 'keys'
        for path in (self.gh / 'run', self.keys, folder / 'bin'):
            path.mkdir(parents=True)
        (folder / 'bin' / 'gh').write_text(GH)
        (folder / 'bin' / 'gh').chmod(0o755)
        for name in ('one', 'two'):
            openssl('ecparam', '-name', 'prime256v1', '-genkey', '-noout', '-out', folder / 'plain.pem')
            openssl('ec', '-in', folder / 'plain.pem', '-aes256', '-passout', 'pass:secret', '-out', folder / (name + '.pem'))
            openssl('ec', '-in', folder / 'plain.pem', '-pubout', '-out', folder / (name + '.pub.pem'))
        shutil.copy('%s.pub.pem' % self.key, self.keys / 'lanot-ota.pub.pem')
        self.env = {**os.environ, 'FAKE_GH': str(self.gh), 'PATH': '%s:%s' % (folder / 'bin', os.environ['PATH'])}
        self.built = folder / 'built'
        if built:
            shutil.copytree(built, self.built)
        else:
            self.build()

    def build(self, version=TAG):
        shutil.rmtree(self.built, ignore_errors=True)
        self.built.mkdir()
        key = ota_image.read_public_key(folder_key(self))
        for image in release.IMAGES:
            payload = make_image(image, version, key)
            packed = ota_image.join(payload, ota_image.make_header(payload, 1, 0))
            (self.built / (release.name_of(image) + '.unsigned.bin')).write_bytes(packed)
            (self.built / (release.name_of(image) + '.full.bin')).write_bytes(b'\xff' * 4096 + payload)
        (self.built / 'NODEMCU32S-v1.29.0.bin').write_bytes(b'MicroPython')
        (self.built / 'WIPY_write_flash.cmd').write_bytes(b'curl')

    def run(self, *args, text='', ok=True, says=''):
        """release.py, with `text` typed at the terminal: getpass falls back to stdin without one."""
        result = subprocess.run([sys.executable, '-B', str(TOOLS / 'release.py'), *map(str, args)], env=self.env, input=text,
                                universal_newlines=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=str(self.folder),
                                start_new_session=True)
        if (result.returncode == 0) != ok or says not in result.stdout or 'Traceback' in result.stdout:
            sys.exit('%s: status %d, expected "%s" in:\n%s' % (args, result.returncode, says, result.stdout))
        assert 'secret' not in result.stdout.replace('one.pem', '')
        return result.stdout

    def collect(self, **expected):
        return self.run('collect', TAG, self.built, '--keys', self.keys, **expected)

    def finish_run(self):
        """What the job `collect` of the workflow leaves behind. There is no release yet."""
        for name in ('files', 'run', 'assets'):
            shutil.rmtree(self.gh / name, ignore_errors=True)
        shutil.copytree(self.built, self.gh / 'assets')
        (self.gh / 'run').mkdir()
        shutil.copy(self.built / 'SHA256SUMS', self.gh / 'run')
        self.change(isDraft=False, body='', log=[], commit=COMMIT, run_commit=COMMIT, on_main='behind', drafts=[],
                    published=['v0.2.5', 'v0.2.4', 'v0.2.4-mpy1.20-fix', 'hub-v0.9.0', 'v0.10.0'])

    def make_draft(self, tag=TAG, **expected):
        return self.run('draft', tag, '-R', 'someone/firmware', **expected)

    def draft(self):
        self.finish_run()
        self.make_draft()
        self.change(published=['v0.2.5', 'v0.2.4-mpy1.20-fix', 'hub-v0.9.0'])

    def sign_folder(self, key, output=None, **expected):
        """What the job `sign` of the workflow does."""
        output = output or self.folder / 'signed'
        shutil.rmtree(output, ignore_errors=True)
        text = self.run('sign-folder', TAG, self.built, output, '--key', key, '--keys', self.keys, **expected)
        assert output.exists() == expected.get('ok', True)
        return text

    @property
    def state(self):
        return json.loads((self.gh / 'state.json').read_text())

    def change(self, **values):
        state = self.state if (self.gh / 'state.json').exists() else {}
        state.update(values)
        (self.gh / 'state.json').write_text(json.dumps(state))

    def sign(self, password='secret', key=None, tag=TAG, **expected):
        return self.run('sign', tag, '-R', 'someone/firmware', '--keys', self.keys, '--key', key or '%s.pem' % self.key,
                        text=password + '\n', **expected)

    def publish(self, *args, text=TAG, **expected):
        return self.run('publish', TAG, '-R', 'someone/firmware', '--keys', self.keys, *args, text=text + '\n', **expected)

    def file(self, index, ending):
        return self.gh / 'files' / (release.name_of(release.IMAGES[index]) + ending)

    def names(self):
        return {path.name for path in (self.gh / 'files').iterdir()}


def folder_key(world):
    return '%s.pub.pem' % world.key


def in_the_workflow(world):
    """The job `sign`: with a key without a password, in a folder, and without GitHub."""
    ci, signed = world.folder / 'ci.pem', world.folder / 'signed'
    world.collect()
    openssl('ecparam', '-name', 'prime256v1', '-genkey', '-noout', '-out', ci)
    world.sign_folder(ci, ok=False, says='belongs to none of the public keys')
    openssl('ec', '-in', ci, '-pubout', '-out', world.keys / 'lanot-ci.pub.pem')
    (world.gh / 'state.json').unlink(missing_ok=True)  # a call of gh would stop

    says = world.sign_folder(ci, says='lanot-ci.pub.pem')  # finds the public key by itself, although there are two
    assert ci.read_text().splitlines()[1] not in says
    sums = release.read_sums(signed / 'SHA256SUMS')
    names = {release.name_of(image) for image in release.IMAGES}
    assert {path.name for path in signed.iterdir()} == {name + '.ota.bin' for name in names} | {'SHA256SUMS'}
    for name in names:
        payload, key = ota_image.verify_image((signed / (name + '.ota.bin')).read_bytes(), [world.keys / 'lanot-ci.pub.pem'])
        assert payload == ota_image.split((world.built / (name + '.unsigned.bin')).read_bytes())[0]
    # What the release job checks: the checksums are those of the release, with every other file as it was built
    everything = {path.name: path for path in world.built.iterdir() if not path.name.endswith('.unsigned.bin')}
    everything.update({path.name: path for path in signed.iterdir()})
    del everything['SHA256SUMS']
    assert sums == {name: release.digest(path) for name, path in everything.items()}

    # Refusals. None of them leaves a folder with something in it
    world.sign_folder(world.folder / 'one.pem', ok=False, says='without a password')
    world.sign_folder(world.folder / 'none.pem', ok=False, says='there is no')
    (world.folder / 'broken.pem').write_text('')
    world.sign_folder(world.folder / 'broken.pem', ok=False, says='cannot read the private key')
    path = world.built / (release.name_of(release.IMAGES[-1]) + '.unsigned.bin')
    good = path.read_bytes()
    path.write_bytes(good[:100] + bytes([good[100] ^ 1]) + good[101:])
    world.sign_folder(ci, ok=False, says='does not have the checksum')
    path.unlink()
    world.sign_folder(ci, ok=False, says='is missing')
    path.write_bytes(good)
    openssl('ecparam', '-name', 'secp384r1', '-genkey', '-noout', '-out', world.folder / 'p384.pem')
    world.sign_folder(world.folder / 'p384.pem', ok=False, says='is not an uncompressed P-256')
    for key in world.keys.iterdir():
        key.rename(world.folder / ('away.' + key.name))
    world.sign_folder(ci, ok=False, says='there is no public key')
    for key in world.folder.glob('away.*'):
        key.rename(world.keys / key.name[len('away.'):])
    (world.keys / 'lanot-ci.pub.pem').unlink()
    (world.built / 'SHA256SUMS').unlink()


def drafts(world):
    """The owner makes the draft when the workflow has not signed."""
    world.build()
    world.collect()
    world.finish_run()
    world.make_draft(tag='v0.3.0-rc1', ok=False, says='is not a version')
    for changed, says in ((dict(run_commit='another one'), 'there is no run'), (dict(on_main='diverged'), 'is not on main'),
                          (dict(published=[TAG]), 'already'), (dict(drafts=[TAG]), 'already')):
        world.finish_run()
        world.change(**changed)
        world.make_draft(ok=False, says=says)
        assert not (world.gh / 'files').exists()
    world.finish_run()
    (world.gh / 'assets' / 'WIPY_write_flash.cmd').write_bytes(b'changed')
    world.make_draft(ok=False, says='do not have the checksums')
    world.finish_run()
    world.make_draft()
    assert world.state['isDraft'] and world.state['since'] == 'v0.2.5'
    assert world.names() == {path.name for path in world.built.iterdir()}
    assert 'release.py sign ' + TAG in world.state['body']

    # Both public keys are in the repository, and the owner has the reserve key
    shutil.copy(world.folder / 'two.pub.pem', world.keys / 'another.pub.pem')
    world.sign(ok=False, says='several public keys')
    world.run('sign', TAG, '-R', 'someone/firmware', '--keys', world.keys, '--key', world.folder / 'one.pem',
              '--public-key', world.keys / 'lanot-ota.pub.pem', text='secret\n')
    world.publish('--check', says='signed with lanot-ota.pub.pem')
    (world.keys / 'another.pub.pem').unlink()
    (world.built / 'SHA256SUMS').unlink()


def whole_way(world, password='secret'):
    """From the files of the jobs to the published release."""
    world.collect(says='lanot-nodetest-esp32-nodemcu-32s.unsigned.bin')
    world.draft()
    before = world.names()
    assert not any(name.endswith('.ota.bin') for name in before)
    world.publish(ok=False, says='missing')  # nothing is signed yet
    world.sign(password)
    after = world.names()
    signed = {release.name_of(image) + '.ota.bin' for image in release.IMAGES}
    assert after == {name for name in before if not name.endswith('.unsigned.bin')} | signed
    for name in signed:
        payload, _ = ota_image.verify_image((world.gh / 'files' / name).read_bytes(), [folder_key(world)])
        assert payload == ota_image.split((world.built / name.replace('.ota.bin', '.unsigned.bin')).read_bytes())[0]
    world.publish('--check', says='Not published')
    assert world.state['isDraft']
    world.publish(text='yes', ok=False, says='not published')
    assert world.state['isDraft']
    world.publish(says='Published')
    state = world.state
    assert not state['isDraft'] and state['latest']
    assert state['body'].startswith("## What's Changed") and 'owner:' not in state['body']
    changes = len(state['log'])
    world.sign(password, ok=False, says='published already')
    world.publish(ok=False, says='published already')
    assert len(world.state['log']) == changes


def refusals(world):
    def again():
        world.build()
        world.collect()
        world.draft()

    def nothing_changed():
        assert world.state['log'] == [] and world.state['isDraft']

    # sign: the draft is not what the run has built, or the run is not that of the tag
    again()
    world.file(0, '.unsigned.bin').write_bytes(world.file(6, '.unsigned.bin').read_bytes())
    world.sign(ok=False, says='is not what the workflow has built')
    nothing_changed()
    again()
    world.file(3, '.unsigned.bin').unlink()
    world.sign(ok=False, says='the draft has neither')
    nothing_changed()
    again()
    world.change(run_commit='another one')
    world.sign(ok=False, says='there is no run')
    again()
    world.change(on_main='diverged')
    world.sign(ok=False, says='is not on main')
    again()
    world.sign('wrong', ok=False, says='openssl could not sign')
    world.sign(key=world.folder / 'two.pem', ok=False, says='the signature is wrong')  # not the key in the repository
    world.sign(key=world.folder / 'three.pem', ok=False, says='there is no')
    world.sign(tag='v0.3.0-rc1', ok=False, says='is not a version')
    nothing_changed()

    # Cut off in the middle of the upload, and while the unsigned ones are removed
    world.change(stop_after=release.name_of(release.IMAGES[4]) + '.ota.bin')
    world.sign(ok=False, says='gh release failed'.replace('release failed', 'release upload failed'))
    world.publish(ok=False, says='does not belong')
    world.change(stop_after='')
    world.file(1, '.unsigned.bin').unlink() if world.file(1, '.ota.bin').exists() else None
    world.sign()
    world.publish('--check')
    world.sign()  # once more is allowed as long as it is a draft
    world.publish('--check')

    # publish: missing, wrongly signed, not signed, another image, changed other files, extra files
    def signed():
        again()
        world.sign()
        world.change(log=[])

    def refused(says):
        for args in ((), ('--check',)):
            world.publish(*args, ok=False, says=says)
        nothing_changed()

    signed()
    world.file(2, '.ota.bin').unlink()
    refused('missing        lanot-nodetest-esp32s31-esp32-s31-coreboard.ota.bin')
    signed()
    path = world.file(5, '.ota.bin')
    good = path.read_bytes()
    payload = ota_image.split(good)[0]
    header = ota_image.make_header(payload, 1, 1, ota_image.key_id_of(ota_image.read_public_key(world.folder / 'two.pub.pem')), 64)
    (world.folder / 'header').write_bytes(header)
    openssl('dgst', '-sha256', '-sign', world.folder / 'two.pem', '-passin', 'pass:secret', '-out', world.folder / 'signature', world.folder / 'header')
    path.write_bytes(ota_image.join(payload, header, ota_image.raw_signature((world.folder / 'signature').read_bytes())))
    refused('signed with another key')
    path.write_bytes(good[:-20] + bytes([good[-20] ^ 1]) + good[-19:])
    refused('the signature is wrong')
    path.write_bytes(ota_image.join(payload, ota_image.make_header(payload, 1, 0)))
    refused('not signed')
    path.write_bytes(good[:100] + bytes([good[100] ^ 1]) + good[101:])
    refused('do not match')
    path.write_bytes(world.file(4, '.ota.bin').read_bytes())
    refused('it says')
    path.write_bytes(good)
    full = world.file(7, '.full.bin')
    full_good = full.read_bytes()
    full.write_bytes(b'\0' + full_good[1:])
    refused('is not what the workflow has built')
    full.write_bytes(full_good)
    (world.gh / 'files' / 'extra.ota.bin').write_bytes(good)
    refused('does not belong extra.ota.bin')
    (world.gh / 'files' / 'extra.ota.bin').unlink()
    sums = world.gh / 'files' / 'SHA256SUMS'
    sums.write_text(sums.read_text().replace('a', 'b'))
    refused('SHA256SUMS is wrong')
    # Signed with the right key, but another build
    signed()
    first = world.file(0, '.ota.bin').read_bytes()
    signed()
    world.file(0, '.ota.bin').write_bytes(first)
    refused('is not what the workflow has built')
    # A fix for an older version is not the latest release
    signed()
    world.change(published=['v0.2.5', 'v0.10.0'])
    world.publish()
    assert not world.state['latest']

    # collect: a job that built something else
    for index, change, says in ((0, dict(version='v0.2.9'), 'it says'), (3, dict(board='lolin-d1-mini'), 'it says'),
                                (8, dict(key=bytes(65)), 'none of the public keys')):
        world.build()
        image = release.IMAGES[index]
        values = dict(version=TAG, key=ota_image.read_public_key(folder_key(world)))
        values.update(change)
        payload = make_image(image, **values)
        name = release.name_of(image)
        (world.built / (name + '.unsigned.bin')).write_bytes(ota_image.join(payload, ota_image.make_header(payload, 1, 0)))
        (world.built / (name + '.full.bin')).write_bytes(payload)
        world.collect(ok=False, says=says)
    world.build()
    shutil.copy(world.built / 'lanot-bridge-esp32-nodemcu-32s.full.bin', world.built / 'lanot-nodetest-esp32-nodemcu-32s.full.bin')
    world.collect(ok=False, says='another application')
    world.build()
    (world.built / 'lanot-bridge-esp32c6-esp32-c6-devkitc-1.unsigned.bin').unlink()
    world.collect(ok=False, says='is missing')
    world.build()
    (world.built / 'more.ota.bin').write_bytes(b'')
    world.collect(ok=False, says='does not belong here')

    # Before there is a key: nothing to sign
    world.build()
    (world.keys / 'lanot-ota.pub.pem').unlink()
    world.collect()
    world.draft()
    assert not any(name.endswith('.unsigned.bin') for name in world.names()) and len(world.names()) == len(release.IMAGES) + 3
    world.sign(ok=False, says='there is no public key')
    world.publish(ok=False, says='there is no public key')
    nothing_changed()


def main():
    with tempfile.TemporaryDirectory() as folder:
        if len(sys.argv) == 3:
            whole_way(World(pathlib.Path(folder), sys.argv[1], sys.argv[2]), '')
        else:
            world = World(pathlib.Path(folder))
            in_the_workflow(world)
            whole_way(world)
            drafts(world)
            refusals(world)
    print('release_test: passed')


if __name__ == '__main__':
    main()
