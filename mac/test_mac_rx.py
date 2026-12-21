# SPDX-License-Identifier: GPL-3.0-or-later
"""Test the portable MAC and optionally replay the bench's channel-15 PCAP."""
import argparse
import os
from pathlib import Path
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
MAC = Path(__file__).resolve().parent
LRWPAN = ROOT / "components" / "lrwpan"


def extract_psdus(path):
    stream = bytearray()
    with path.open("rb") as capture:
        magic, major, minor, _, _, _, linktype = struct.unpack("<IHHIIII", capture.read(24))
        if (magic, major, minor, linktype) != (0xa1b2c3d4, 2, 4, 283):
            raise ValueError("Expected the little-endian 802.15.4 TAP benchmark capture")
        while record := capture.read(16):
            _, _, size, original = struct.unpack("<IIII", record)
            payload = capture.read(size)
            if len(payload) != size or size != original or size < 4:
                raise ValueError("Truncated PCAP record")
            offset = int.from_bytes(payload[2:4], "little")
            psdu = payload[offset:]
            if not 4 <= offset < size or not 5 <= len(psdu) <= 127:
                raise ValueError("Invalid TAP header or PSDU size")
            stream.append(len(psdu))
            stream.extend(psdu)
    return stream


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--capture", type=Path, help="Optional original channel-15 PCAP")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        suites = {
            "rx": [MAC / "mac_rx.c", LRWPAN / "frame.c"],
            "tx": [MAC / "mac_tx.c", MAC / "mac_rx.c"],
            "ack": [MAC / "mac_ack.c"],
            "csma": [MAC / "mac_csma.c"],
            "dedup": [MAC / "mac_dedup.c"],
        }
        for name, sources in suites.items():
            exe = Path(tmp) / f"mac-{name}"
            subprocess.run(
                [os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
                 "-pedantic", "-g", "-fsanitize=undefined", "-fno-sanitize-recover=all",
                 "-I", str(LRWPAN / "include"), str(MAC / f"test_mac_{name}.c"),
                 *(str(path) for path in sources), "-o", str(exe)],
                check=True,
            )
            if name == "rx" and args.capture:
                subprocess.run([exe, "--captured-pan-c849"], input=extract_psdus(args.capture), check=True)
            else:
                subprocess.run([exe], check=True)
            print(f"MAC {name} suite passed", flush=True)


if __name__ == "__main__":
    main()
