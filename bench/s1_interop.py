# SPDX-License-Identifier: GPL-3.0-or-later
"""Run finite bidirectional WPAN tests on two Zephyr wpan shell ports."""
import argparse
import re
import time
from contextlib import ExitStack

import serial

ANSI = re.compile(r"\x1b\[[0-?]*[ -/]*[@-~]")
PROMPT = re.compile(r"uart:~\$\s*$")
TX = re.compile(r"tx done: sent (\d+) ok (\d+) noack (\d+) busy (\d+) err (\d+)")
RX = re.compile(r"rx frames (\d+) test (\d+) bad (\d+) dups (\d+) lost (\d+)")
STATUS = re.compile(r"radio (\S+) (on|off), caps \S+, chan (\d+) .*pan (\w+), addr (\w+)")
RING = re.compile(r"ring status \d+ units (\d+) lost pairs (\d+), phy read (\d+) skipped (\d+)")
TRACKERS = re.compile(
    r"phy trackers: preamble (\d+), sfd (\d+), psdu (\d+); "
    r"dropped (\d+) before the sfd, (\d+) in frames, (\d+) short phr; "
    r"fcs bad (\d+) good (\d+)"
)
ACKS_DUE = re.compile(
    r"acks due (\d+) fired (\d+) arm failed (\d+) fire failed (\d+) "
    r"cancelled (\d+) no dst (\d+)"
)
ACK_VERDICT = re.compile(
    r"ack verdict after frame end: avg (\d+) max (\d+) us, (\d+) late; "
    r"phy behind at the arm max (\d+) us"
)
BURSTS = re.compile(
    r"bursts fired (\d+) \(late (\d+), front end (\d+)\) cancelled (\d+) "
    r"timeouts (\d+) skipped (\d+) arm late (\d+); "
    r"start after frame end min (\d+) max (\d+) last (\d+) us"
)


def valid_gain(value):
    if value is None or value == "auto":
        return True
    try:
        return -1 <= int(value) <= 255
    except ValueError:
        return False


def shell_value(value):
    """Quote negative numbers so Zephyr's shell does not parse them as flags."""
    text = str(value)
    return f'"{text}"' if text.startswith("-") else text


class BenchShell:
    def __init__(self, port, stack):
        self.port = port
        self.last_output = ""
        self.console = serial.Serial(port=None, baudrate=115200, timeout=0.1)
        self.console.port = port
        self.console.dtr = False
        self.console.rts = False
        self.console.open()
        stack.callback(self.console.close)

    def command(self, command, expected=PROMPT, timeout=4, prompt_after=False):
        self.console.reset_input_buffer()
        print(f"> {self.port} {command}", flush=True)
        self.console.write((command + "\r").encode("ascii"))
        raw = bytearray()
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            raw.extend(self.console.read(self.console.in_waiting or 1))
            output = ANSI.sub("", raw.decode(errors="replace"))
            match = expected.search(output)
            # A counter line can arrive well before the rest of the status.
            # Demand the following prompt so the whole reply is captured.
            if match and (not prompt_after or PROMPT.search(output[match.end():])):
                self.last_output = output.strip()
                print(self.last_output, flush=True)
                return match
        raise RuntimeError(f"{self.port} timed out on {command!r}: {raw.decode(errors='replace')}")

    def cleanup(self):
        for command in ("wpan stop", "wpan off"):
            try:
                self.command(command, timeout=2)
            except (OSError, RuntimeError) as error:
                print(f"Cleanup: {error}", flush=True)

    def configure(self, channel, pan, address, txpower=None, rxgain=None):
        self.command("sniffer stop")
        settings = [f"chan {channel}", f"pan {pan:#06x}", f"addr {address:#06x}",
                    "promisc 0", "print 0"]
        self.command("wpan set " + " ".join(settings))
        # The shell drops long command lines, so keep radio-specific tuning in
        # a second short command.
        tuning = []
        if txpower is not None:
            tuning.append(f"txpower {shell_value(txpower)}")
        if rxgain is not None:
            tuning.append(f"rxgain {shell_value(rxgain)}")
        if tuning:
            self.command("wpan set " + " ".join(tuning))
        self.command("wpan on")
        state = self.command("wpan status", STATUS)
        role, power, actual_channel, actual_pan, actual_addr = state.groups()
        if (power, int(actual_channel), int(actual_pan, 16), int(actual_addr, 16)) != (
            "on", channel, pan, address
        ):
            raise RuntimeError(f"{self.port} did not accept bench configuration")
        return role


def receiver_diagnostics(output):
    """Extract the counters that explain delivery or ACK failures."""
    fields = []
    trackers = TRACKERS.search(output)
    if trackers:
        fields.append(
            "phy " + " ".join(
                f"{name}={value}" for name, value in zip(
                    ("preamble", "sfd", "psdu", "drop_before", "drop_in",
                     "short_phr", "fcs_bad", "fcs_good"), trackers.groups()
                )
            )
        )
    ring = RING.search(output)
    if ring:
        fields.append(
            f"ring units={ring.group(1)} lost_pairs={ring.group(2)} "
            f"skipped={ring.group(4)}"
        )
    due = ACKS_DUE.search(output)
    if due:
        fields.append(
            f"acks due={due.group(1)} fired={due.group(2)} "
            f"cancelled={due.group(5)}"
        )
    verdict = ACK_VERDICT.search(output)
    if verdict:
        fields.append(
            f"ack_verdict avg={verdict.group(1)} max={verdict.group(2)} "
            f"late={verdict.group(3)}"
        )
    bursts = BURSTS.search(output)
    if bursts:
        fields.append(
            f"bursts fired={bursts.group(1)} late={bursts.group(2)} "
            f"cancelled={bursts.group(4)} "
            f"start_min={bursts.group(8)} start_max={bursts.group(9)}"
        )
    return " ".join(fields)


def trial(tx, rx, address, count, payload, interval, ack, min_rx_percent):
    rx.command("wpan clear")
    tx.command("wpan clear")
    dst = address if ack else 0xffff
    tx.command(
        f"wpan tx {count} {interval} {payload} {dst:#06x} {int(ack)} 0",
        TX, timeout=count * (interval / 1000 + 0.02) + 10, prompt_after=True,
    )
    result = TX.search(tx.last_output)
    # Wait for the prompt: matching the first counter line returns before the
    # PHY and ACK diagnostics have reached the host.
    rx.command("wpan status", RX, prompt_after=True)
    received = RX.search(rx.last_output)
    if result is None or received is None:
        raise RuntimeError(f"incomplete counters for {tx.port}->{rx.port}")
    sent, ok, noack, busy, error = map(int, result.groups())
    _, test, bad, duplicates, gaps = map(int, received.groups())
    print(
        f"RESULT {tx.port}->{rx.port} psdu={payload + 11} ack={int(ack)} "
        f"sent={sent} ok={ok} noack={noack} busy={busy} error={error} "
        f"received={test} bad={bad} duplicates={duplicates} gaps={gaps}",
        flush=True,
    )
    # The same status carries the PHY and ACK counters. Keep them per trial so
    # a delivery failure can be separated from late or missing ACKs.
    diagnostics = receiver_diagnostics(rx.last_output)
    if diagnostics:
        print(
            f"DIAG {tx.port}->{rx.port} psdu={payload + 11} ack={int(ack)} "
            f"{diagnostics}", flush=True,
        )
    return (
        sent == count and test * 100 >= min_rx_percent * count
        and not (bad or busy or error)
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dut", required=True, help="StickS3 benchmark shell port")
    parser.add_argument("--peer", required=True, help="Second wpan benchmark shell port")
    parser.add_argument("--channel", type=int, choices=range(11, 27), default=15)
    parser.add_argument("--pan", type=lambda n: int(n, 0), default=0x5D71)
    parser.add_argument("--count", type=int, default=100)
    parser.add_argument("--interval-ms", type=int, default=25)
    parser.add_argument("--min-rx-percent", type=int, choices=range(1, 101),
                        default=99, metavar="1..100", help="per-trial receive threshold")
    parser.add_argument("--lo", choices=("above", "below"), help="software-radio RX LO side")
    parser.add_argument(
        "--txpower", type=int, help="both boards' TX power in dBm (-40..30)"
    )
    parser.add_argument(
        "--rxgain", help="both boards' RX gain: auto or an index (-1..255)"
    )
    parser.add_argument(
        "--dut-rxgain", help="DUT RX gain, overriding --rxgain"
    )
    parser.add_argument(
        "--peer-rxgain", help="peer RX gain, overriding --rxgain"
    )
    args = parser.parse_args()
    if args.dut.casefold() == args.peer.casefold():
        parser.error("DUT and peer must use different ports")
    if not 1 <= args.count <= 1000 or not 10 <= args.interval_ms <= 1000:
        parser.error("use 1–1,000 frames per trial and intervals of 10–1,000 ms")
    if not 0 <= args.pan < 0xffff:
        parser.error("use a non-broadcast PAN ID")
    if args.txpower is not None and not -40 <= args.txpower <= 30:
        parser.error("use a TX power of -40 to 30 dBm")
    for option, value in (("--rxgain", args.rxgain),
                          ("--dut-rxgain", args.dut_rxgain),
                          ("--peer-rxgain", args.peer_rxgain)):
        if not valid_gain(value):
            parser.error(f"use auto or an RX gain index of -1 to 255 for {option}")

    with ExitStack() as stack:
        dut = BenchShell(args.dut, stack)
        peer = BenchShell(args.peer, stack)
        stack.callback(dut.cleanup)
        stack.callback(peer.cleanup)
        dut_gain = args.dut_rxgain or args.rxgain
        peer_gain = args.peer_rxgain or args.rxgain
        if dut.configure(args.channel, args.pan, 1, args.txpower, dut_gain) != "zsdr_154":
            raise RuntimeError("DUT is not running zsdr_154")
        role = peer.configure(args.channel, args.pan, 2, args.txpower, peer_gain)
        print(f"Peer driver: {role}; timing counters are diagnostic", flush=True)
        for board, driver in ((dut, "zsdr_154"), (peer, role)):
            if driver == "zsdr_154":
                if args.lo:
                    board.command(f"wpan set lo {args.lo}")
                board.command("wpan set ack 192,512")
        results = []
        for payload in (16, 116):
            for ack in (False, True):
                for tx, rx, address in ((dut, peer, 2), (peer, dut, 1)):
                    results.append(trial(tx, rx, address, args.count, payload, args.interval_ms,
                                         ack, args.min_rx_percent))
        print(f"Receive threshold ({args.min_rx_percent}%): {sum(results)}/{len(results)} trials passed")
        return 0 if all(results) else 1


if __name__ == "__main__":
    raise SystemExit(main())
