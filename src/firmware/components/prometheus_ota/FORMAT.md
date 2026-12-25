# Trailer of OTA images and modules, version 1

A file that is installed over the network ends with a trailer that says what the file is, and carries its hash and
optionally a signature. The algorithm is a field, so signing can be turned on or changed without a new format.
`tools/ota_image.py` writes it and `image_trailer.cpp` checks it.

The payload comes first and is unchanged, so an app image with a trailer can still be flashed over USB. Numbers are
little endian.

| Offset | Size | Field |
|---|---|---|
| 0 | n | Payload. An app image is always a multiple of 16 bytes |
| n | 8 | `LANOTIMG` |
| n + 8 | 1 | Format version, 1 |
| n + 9 | 1 | Payload type: 1 app image, 2 module |
| n + 10 | 1 | Algorithm, see below |
| n + 11 | 1 | 0 |
| n + 12 | 4 | Length of the payload, n |
| n + 16 | 32 | SHA-256 of the payload |
| n + 48 | 8 | Key ID: the first 8 bytes of the SHA-256 of the public key. 0 without a signature |
| n + 56 | 2 | Length of the signature, s |
| n + 58 | 6 | 0 |
| n + 64 | s | Signature, followed by zeros up to a multiple of 16 |
| | 4 | Length of the trailer, from `LANOTIMG` to the end |
| | 8 | 0 |
| | 4 | `LNTE`, the end of the file |

The multiple of 16 is what flash encryption writes at a time, so the end of the trailer is in flash before the image is
checked.

| Algorithm | Name | Signature | Public key |
|---|---|---|---|
| 0 | none | none | none |
| 1 | ECDSA P-256 with SHA-256 | 64 bytes: r and s, 32 bytes each, big endian | 65 bytes: `04`, x, y |

Other numbers are free, for example for ML-DSA; the length field is large enough for its signatures.

What is signed is the 64 bytes from `LANOTIMG` up to the signature. They contain the hash and the length of the payload,
its type and the algorithm, so none of those can be changed on its own, and a signed module cannot pass for an image.

## What a device accepts

- Always: a complete trailer of version 1 with zeros where this page says 0, the expected type, and the right hash.
- With public keys in the running firmware (`CONFIG_LANOT_OTA_PUBLIC_KEYS`): also a signature that fits one of them. A
  file without one, or with an algorithm that the firmware does not know, is refused.
- Without public keys: a signature is ignored, whatever its algorithm. So releases can be signed before the devices ask
  for it.

The chip is checked through the header of the app image, and the device through its project name. The trailer does not
prevent going back to an older image that is properly signed; that is anti-rollback, in the release profile.
