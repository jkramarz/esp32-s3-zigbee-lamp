# SPDX-License-Identifier: GPL-3.0-or-later
"""Read a StickS3 benchmark shell over USB with pyserial installed."""
import argparse
import time

import serial


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port", help="Serial port, such as COM4")
    parser.add_argument("commands", nargs="*", default=["wpan status"])
    args = parser.parse_args()
    with serial.Serial(args.port, 115200, timeout=0.1) as console:
        console.write(b"\r")
        for command in args.commands:
            print(f"> {command}", flush=True)
            console.write(command.encode("ascii") + b"\r")
            end = time.monotonic() + 1.5
            while time.monotonic() < end:
                data = console.read(4096)
                if data:
                    print(data.decode("utf-8", errors="replace"), end="", flush=True)
            print()


if __name__ == "__main__":
    main()
