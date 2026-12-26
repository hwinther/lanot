# Signed commands

Commands that restart, stop, update or reconfigure a device need a signature when they come over the network. Reading
values and the ordinary functions of a device, such as switching a LED, do not. This is the same on all four chips, and
only in the C/C++ firmware: the MicroPython version has no signatures.

A signature is an HMAC-SHA-256 over the command, with a key that only the device and its owner have, and a number that
only goes up. It is made by whoever holds the key: a hub or a proxy in between passes it on and needs no key.

> **For now the nodetest images are open.** Both nodetest configurations have `allow_unsigned = true` until the devices have keys, see
> [issue 85](https://github.com/hwinther/lanot/issues/85). Until a device has a key, anyone on the network can restart, stop, update and
> reconfigure it, as before there were signatures. A device with a key always wants signatures.

## Which commands

The property is `auth` in the table of each command (`lanot_auth_t` in
[lanot_core.h](../src/firmware/components/prometheus_core/include/lanot/lanot_core.h)), and `/schema/v2` has it.

| `auth` | Over the network | From the setup network | Console | Commands |
|---|---|---|---|---|
| `signed` | signed | signed | yes | `reset`, `die`, `ota`, `os` (start an update) |
| `signed_or_setup` | signed | yes | yes | `connect`, `wc`, `wf` (forget), `wa` (scan, which takes the radio off its channel), and `name` with a name: without one it only reads, which is open |
| `signed_or_setup`, the strict kind | signed, **also with `allow_unsigned`** | yes | yes | `ou` (where updates come from). Without a key it is refused over the network |
| `signed_args` | reads without its arguments, signed with them | the same | yes | `dsv` (reads the DS1307, or sets its clock) |
| `local` | no | yes, with limits | yes | `key` |
| none, or `open` | yes | yes | yes | everything else |

"From the setup network" means over TCP or HTTP, by a client of the network that the device itself opens. It had to know the
password of that network, which is random for each device and only shown on its display and console. A datagram never counts
as that, because anyone can write any sender on it.

Outputs (LED, NeoPixel, display, the pins and infrared of the Nano) stay open on purpose. They are what the device is for,
existing clients use them without a key, and nothing of it is stored. A device that switches something that matters needs a
module of its own with `LANOT_SIGNED` in its table.

[`name`](../src/firmware/README.md#a-name-for-each-device) gives the device another name. It is signed because the owner knows the
device by it: someone who can swap the names of two devices can make the owner switch the wrong one.

[`ou`](../src/firmware/components/prometheus_ota/README.md#the-address-on-the-device) is the only command that takes an address for updates. On an ESP32
whose image has no public key, whoever chooses the address chooses the firmware, so `allow_unsigned` never opens it. No answer has the
address in it.

`rescan` is open too: it finds out again what is connected, and forgets nothing.

## The key

32 random bytes, a different key for each device. You make it, and it never goes into the repository, an image or CI: the
images are public, so a key in one would be too.

```sh
umask 077
openssl rand -hex 32 > <file outside the repository>
```

Keep it in a password manager as well. The device cannot show it again.

There are two ways to give it to the device, and both need someone near it:

- **On the serial console**, at any time: `key <the 64 hex digits>`. This also replaces a key.
- **On the setup network**, for a device that has no key yet: join it, then

  ```sh
  curl --get --data-urlencode "value=$(cat <file>)" http://192.168.4.1:8080/key
  ```

  or open `http://192.168.4.1:8080/`, "Device functions", and enter it on the card "Access". That network is encrypted with its
  password. A key that is set already cannot be changed this way.

The device keeps the key in NVS, next to the WiFi credentials. Updates keep it; `erase-flash` does not.

**A lost key** is replaced on the console with `key <new>`, or removed with `key none`. There is no way over the network.

**After `erase-flash`, use a new key.** The number starts from the beginning again, so with the old key everything that was
signed before could be sent again.

### Without a key

The device refuses these commands over the network and says so on the console when it starts. The console and the setup
network are enough to get it on a network and give it a key, so nobody is locked out.

`allow_unsigned = true` at the top of the device configuration opens them to everyone for as long as there is no key, as it was
before, except `ou`. The console warns about it at every start, and `auth` answers `unsigned`. Once a key is set, the option does nothing. It is
on in the nodetest configurations [for now](https://github.com/hwinther/lanot/issues/85); without the option the firmware refuses.

## Sending a signed command

The [web page](../src/ui/README.md#the-device-key) of a device or the hub signs with the key that was entered in that browser. On a
command line:

```sh
python3 src/firmware/tools/send_command.py --key-file <file> <address> reset
```

With a generated Python client, on a computer or on MicroPython:

```python
client = NodeTestTcpClient('<address>')
client.set_device_key(open('<file>').read())
client.reset()  # signed from here on, as is die()
client.signed(b'os')  # any other command. prometheus.misc.CommandRefused tells why the device did not take it
```

These clients do not percent-encode arguments, so over HTTP an argument with a space, `%` or `&` does not work, signed or not.

### The format

`auth` tells what a client needs. Anyone may ask:

```
auth
lanot1 a0b1c2d3e4f5 128 key
```

That is the scheme, the ID of the device (its MAC address), the last number that was used, and `key`, `nokey`, `unsigned`
(no key, and `allow_unsigned`: everything but `ou` is open) or `error` (the storage cannot be read; everything is refused).

A signed command has two more arguments:

- `_n`: a decimal number above the last one, by at most 65,536. Normally the last one plus 1.
- `_mac`: 64 hex digits, the HMAC-SHA-256 with the key over these strings, each written as `<length in bytes>:<bytes>,`
  1. `lanot1`, the device ID, and the command
  2. for each argument except `_mac`, sorted by the bytes of its name: the name, then the value. An argument without `=` has
     `-,` in place of the value.

The command is the short one (`os`, not `api/ota/start`) with everything before the arguments, so all of
`connect <ssid>:<password>`. Values are signed as the device sees them, after percent-decoding. That makes the signature
independent of the transport and of the order of the arguments, and a hub may encode them again.

### Examples

With the key `000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f`, which is for tests only.

`reset` with number 1, over UDP or TCP. Signed is `6:lanot1,12:a0b1c2d3e4f5,5:reset,2:_n,1:1,`

```
reset\r_n=1&_mac=6288733fbbb9463ac1eb767958b9295643e7460cb6e1d390aed1f55e26c13b83\n
```

Starting an update with number 2, over HTTP. Signed is `6:lanot1,12:a0b1c2d3e4f5,2:os,2:_n,1:2,`

```
GET /api/ota/start?_n=2&_mac=45b09574ffd948eb6a291b348f5958c65f8eb6c9f279f81bf2c12715d8c5844e
```

### Answers

A refused command does not run and does not use up its number. The answer is `Refused:` and the reason, over HTTP with
status 403:

| Reason | What to do |
|---|---|
| `needs a signature` | |
| `this device has no key yet` | [Give it one](#the-key) |
| `wrong signature` | Another key, or something was changed on the way |
| `number already used` | Ask `auth` again. Another client was faster, or it is a repetition |
| `number too far ahead` | Ask `auth` again |
| `only on the setup network or the serial console` | For `key` |
| `the device cannot read its key`, `cannot store the number` | A problem with its flash |

## The number

A client may use any number above the last one, so it need not know every command that others send. The limit of 65,536 keeps
a client with a mistake from using up all of them at once.

**When the power fails** the number must not go back, or old commands could be sent again. Writing it to flash each time
would be safe, but wears the flash for nothing. So the device writes a number that is 63 ahead of the one it accepts, before
it runs the command, and writes again only when the numbers reach that. After a start it continues from the stored one, which
skips 63 at most.

- One write for 64 signed commands, and one for the first after each start. NVS spreads writes: at 32 bytes each, erasing each
  of its pages 100,000 times takes tens of millions of them.
- Only a correctly signed command causes a write. Nobody without the key can wear the flash or use up numbers.
- 4 billion numbers are enough for 60 million restarts with a command after each.
- If the number cannot be written, the command is refused.

A random number per start instead of a stored one would need no flash at all. It was not chosen because the random numbers of
these chips are only good while the radio is on, and because it needs a second question for each command.

## What this stops, and what it does not

This is for a device **with a key**. While `allow_unsigned` is on and there is no key, none of it is stopped: the device is as open as
before. That includes undoing an update of an ESP8266 with three `reset`s in the first minute of the new image.

| Threat | |
|---|---|
| Someone on the network sends `reset`, `die`, `ota`, `forget` or `connect` | Stopped |
| A web page opened by someone on the network sends them | Stopped |
| Recording a signed command and sending it again, also after a restart | Stopped, by the number |
| Changing a command or its arguments on the way, or sending it to another device | Stopped, by the signature |
| Guessing the key, or flooding the device with wrong signatures to lock the owner out | Stopped: 256 bits, and there is no lockout. The log gets one line a minute |
| **Holding a signed command back** and delivering it later | **Not stopped** until the device has accepted a later number |
| **Reading along.** Commands, answers and the password in `connect` are not encrypted | **Not stopped**, see below |
| **Changing answers**, also the one to `auth`. A client can be told that a command worked | **Not stopped**. A false answer to `auth` cannot make a signature valid that the owner did not intend |
| **Flooding** the device with traffic | **Not stopped**. A signature check costs less than most commands, but any network can be flooded |
| **A stolen device.** Its key can be read from the flash | **Not stopped** without flash encryption. It is only the key of that device, which is why each has its own |
| **A compromised hub or proxy** | It has no keys, so it cannot make commands. It can hold them back, and it serves the page in which a key is entered |
| **Blind TCP** with a made-up address of the setup network, sent from the other network while the setup network is open | Stopped: it needs the sequence number that the device chose, which is random and goes to the setup network |

**Encrypting the password in `connect`** is left out, on purpose. It would need encryption and random numbers in every client for
one argument. Use the setup network, which is encrypted, or the serial console. `connect` works over another network only if
someone has opened the setup network first, and then the password is readable for everyone on the way.
