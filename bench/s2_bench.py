# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the lamp MAC and channel assessment against the second StickS3."""
import argparse
from contextlib import ExitStack
import re
from statistics import median
import time

from s1_interop import BenchShell, RX, shell_value

SAMPLES = re.compile(r"s2 cca clear=(\d+) busy=(\d+) errors=(\d+) min_dbfs=(-?\d+) max_dbfs=(-?\d+)")
COUNTERS = re.compile(r"s2 rx accepted=(\d+) delivered=(\d+) duplicate=(\d+)")
SEND = re.compile(r"s2 send result=(\d+) seq=(\d+) attempts=(\d+) missed_ack=(\d+) clear=(\d+) busy=(\d+)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lamp", default="COM5")
    parser.add_argument("--peer", default="COM14")
    parser.add_argument("--gain", default="50")
    parser.add_argument("--threshold", type=int, help="Override the idle-derived CCA threshold")
    args = parser.parse_args()
    if args.lamp.casefold() == args.peer.casefold():
        parser.error("lamp and peer must be distinct")

    with ExitStack() as stack:
        lamp = BenchShell(args.lamp, stack)
        peer = BenchShell(args.peer, stack)
        stack.callback(lamp.cleanup)
        stack.callback(peer.cleanup)
        for board, address in ((lamp, 2), (peer, 1)):
            board.configure(25, 0x5D71, address, -10, args.gain if board is lamp else "auto")
            # The stock zsdr TX templates are +4 MHz from the LO. Keep the
            # LO below so the test actually transmits on the selected channel.
            board.command("wpan set lo below")

        idle_maxima = []
        for _ in range(5):
            floor = lamp.command("s2 probe 16", SAMPLES, prompt_after=True)
            if int(floor[3]):
                raise RuntimeError("Idle CCA sampling failed")
            idle_maxima.append(int(floor[5]))
        # A nearby burst can spike one idle block. Base the threshold on the
        # typical block maximum and verify it on a separate idle measurement.
        threshold = args.threshold if args.threshold is not None else min(
            0, max(-100, int(median(idle_maxima)) + 6)
        )
        lamp.command(f"s2 threshold {shell_value(threshold)}", re.compile(r"s2 CCA threshold"), prompt_after=True)
        idle = lamp.command("s2 probe 64", SAMPLES, prompt_after=True)
        if int(idle[1]) < 60 or int(idle[3]) != 0:
            raise RuntimeError("Idle channel was not consistently clear")

        peer.command("wpan tx 250 1 116 0xffff 0 0", re.compile(r"tx 250 frames"), prompt_after=True)
        busy = lamp.command("s2 probe 128", SAMPLES, prompt_after=True)
        peer.command("wpan stop")
        if int(busy[2]) == 0 or int(busy[3]) != 0:
            raise RuntimeError("CCA did not distinguish peer traffic from the idle channel")
        time.sleep(0.25)

        before = lamp.command("s2 status", COUNTERS, prompt_after=True)
        peer.command("wpan tx 24 30 16 0x0002 1 0", re.compile(r"tx 24 frames"), prompt_after=True)
        time.sleep(2.0)
        after = lamp.command("s2 status", COUNTERS, prompt_after=True)
        if int(after[2]) <= int(before[2]):
            raise RuntimeError("The lamp MAC did not deliver any addressed replies from its peer")

        peer.command("wpan clear")
        successes = 0
        for counter in range(10, 18):
            send = lamp.command(f"s2 send 0x5d71 2 1 {counter}", SEND, prompt_after=True)
            successes += int(send[1]) == 0
        received = peer.command("wpan status", RX, prompt_after=True)
        if not successes or not int(received[2]):
            raise RuntimeError("Peer did not confirm an adapter-originated transmission")

        missing = lamp.command("s2 send 0x5d71 2 0x0099 99", SEND, prompt_after=True)
        if tuple(map(int, (missing[1], missing[3], missing[4]))) != (2, 4, 4):
            raise RuntimeError("An absent peer did not exhaust the expected ACK retry limit")
        # Set the threshold well below the observed noise floor to exercise a
        # deterministic busy decision on every attempt with the radio running.
        lamp.command('s2 threshold "-100"')
        try:
            blocked = lamp.command("s2 send 0x5d71 2 1 100", SEND, prompt_after=True)
            if tuple(map(int, (blocked[1], blocked[3], blocked[6]))) != (1, 0, 5):
                raise RuntimeError("Persistent busy did not prevent transmission")
        finally:
            lamp.command(f"s2 threshold {shell_value(threshold)}")
        print(
            f"S2 PASS threshold={threshold}dBFS idle_clear={idle[1]}/64 busy={busy[2]}/128 "
            f"lamp_delivered={int(after[2]) - int(before[2])} lamp_tx_acked={successes}/8 "
            "no_ack_attempts=4 busy_checks=5 busy_tx_attempts=0",
            flush=True,
        )


if __name__ == "__main__":
    main()
