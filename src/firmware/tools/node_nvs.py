#!/usr/bin/env python3
"""Makes the NVS partition of a battery node: its configuration, its key and the WiFi network for updates.

    node_nvs.py --conf office.conf --key-file office.key --wifi-file wifi.txt office-nvs.bin
    esptool --chip esp32c6 --port <port> write-flash 0x11000 office-nvs.bin

Each part is optional, but the file replaces everything that is stored on the node. The key file has 64 hex digits, as in
docs/command-authentication.md. The WiFi file has the name of the network in its first line and the password in the second;
without a second line the network is open. The result has the key and the password in it, readable for anyone who gets the
file: it is only readable for you, is refused inside a git repository, and should be deleted after flashing.

Needs the Python package esp-idf-nvs-partition-gen, which is in the image that builds the firmware.
"""

import argparse
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

NVS_SIZE = 0xC000  # devices/nodetest/partitions.esp32c6.csv
MAX_CONFIG_TEXT = 2048  # LANOT_MAX_CONFIG_TEXT in prometheus/limits.hpp


def fail(message):
    sys.exit(f"node_nvs.py: {message}")


def config_text(path):
    """Without comments and empty lines, which the node has no use for."""
    lines = [line.strip() for line in path.read_text(encoding="utf-8").splitlines()]
    text = "".join(f"{line}\n" for line in lines if line and line[0] not in "#;")
    if not text:
        fail(f"{path} is empty")
    if len(text.encode()) > MAX_CONFIG_TEXT:
        fail(f"{path} is too long: {len(text.encode())} bytes without comments, of {MAX_CONFIG_TEXT}")
    return text


def key_hex(path):
    text = path.read_text(encoding="ascii", errors="replace").strip()
    if not re.fullmatch(r"[0-9a-fA-F]{64}", text):
        fail(f"{path} does not have 64 hex digits")
    return text


def credentials_hex(path):
    """As struct Credentials in prometheus_net: 33 and 65 bytes, filled up with zeros."""
    lines = path.read_text(encoding="utf-8").splitlines()
    name = lines[0].encode() if lines else b""
    password = lines[1].encode() if len(lines) > 1 else b""
    if not 1 <= len(name) <= 32:
        fail(f"{path}: the name of a network has 1 to 32 bytes")
    if password and not 8 <= len(password) <= 64:
        fail(f"{path}: a password has 8 to 63 characters, or 64 hex digits")
    if len(password) == 64 and not re.fullmatch(rb"[0-9a-fA-F]{64}", password):
        fail(f"{path}: a password with 64 characters has to be hex digits")
    return (name.ljust(33, b"\0") + password.ljust(65, b"\0")).hex()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--conf", type=Path, help="the configuration of the node")
    parser.add_argument("--key-file", type=Path, help="the device key")
    parser.add_argument("--wifi-file", type=Path, help="name and password of the network for updates")
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    if not (args.conf or args.key_file or args.wifi_file):
        fail("nothing to store")
    output = args.output.resolve()
    if any((folder / ".git").exists() for folder in output.parents):
        fail(f"{output} is in a git repository, choose another folder")

    os.umask(0o077)
    with tempfile.TemporaryDirectory() as folder:
        rows = ["key,type,encoding,value"]
        if args.conf:
            conf = Path(folder, "conf")
            conf.write_text(config_text(args.conf), encoding="utf-8")
            rows += ["lanot_node,namespace,,", f"conf,file,string,{conf}"]
        if args.key_file:
            rows += ["lanot_auth,namespace,,", f"key,data,hex2bin,{key_hex(args.key_file)}"]
        if args.wifi_file:
            rows += ["lanot_net,namespace,,", f"station,data,hex2bin,{credentials_hex(args.wifi_file)}"]
        table = Path(folder, "nvs.csv")
        table.write_text("\n".join(rows) + "\n", encoding="utf-8")
        result = subprocess.run(
            [sys.executable, "-m", "esp_idf_nvs_partition_gen", "generate", table, output, hex(NVS_SIZE)],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, check=False)
        if result.returncode != 0 or not output.exists():
            fail(f"esp_idf_nvs_partition_gen failed:\n{result.stdout}")
    output.chmod(0o600)
    print(f"{output}: write it with esptool to 0x11000, then delete it")


if __name__ == "__main__":
    main()
