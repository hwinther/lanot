#!/usr/bin/env python3
"""Writes golden/qr.txt: QR codes from qrcodegen, for qr_test.cpp.

qrcodegen (https://www.nayuki.io/page/qr-code-generator-library, MIT licence) is another encoder, so a mistake in ours shows.
It is not needed for the tests or the build, only to change the file:

    apt install python3-qrcodegen && python3 dump_qr.py > golden/qr.txt
"""

from qrcodegen import QrCode, QrSegment

PASSWORD = "examplepass2"
TEXTS = [
    "1",
    "a" * 17,  # fills version 1
    "http://192.168.4.1:8080/",
    "WIFI:T:WPA;S:nodetest-1cb58d;P:" + PASSWORD + ";;",
    "WIFI:T:WPA;S:nodetest-000000;P:abcdefghjkmn;;",
    "WIFI:T:WPA;S:nodetest-ffffff;P:222222222222;;",
    "WIFI:T:WPA;S:abcdefghijklmnop-0abcde;P:" + PASSWORD + ";;",  # the longest name in version 3
    "WIFI:T:WPA;S:abcdefghijklmnopq-0abcde;P:" + PASSWORD + ";;",
    "WIFI:T:WPA;S:abcdefghijklmnopqrstuvwxy-0abcde;P:" + PASSWORD + ";;",
    r"WIFI:T:WPA;S:a\\b\;c\,d\:e\"f-0abcde;P:" + PASSWORD + ";;",
    "WIFI:T:WPA;S:" + r"\;" * 25 + "-0abcde;P:" + PASSWORD + ";;",  # the longest one of the firmware
    "\u00e6\u00f8\u00e5 " * 15 + "a",  # fills version 5
]


def main():
    print("# From dump_qr.py. Version 1 to 5, level L, byte mode. # is dark.")
    for text in TEXTS:
        data = text.encode()
        code = QrCode.encode_segments([QrSegment.make_bytes(data)], QrCode.Ecc.LOW, boostecl=False)
        print("text " + "".join(chr(b) if 0x20 <= b < 0x7F and b != 0x5C else "\\x%02x" % b for b in data))
        size = range(code.get_size())
        for y in size:
            print("".join("#" if code.get_module(x, y) else "." for x in size))


if __name__ == "__main__":
    main()
