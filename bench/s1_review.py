# SPDX-License-Identifier: GPL-3.0-or-later
"""Reproduce the two-board S1 functional and delivery scores from a saved log."""
import argparse
from itertools import product
from pathlib import Path
import re

ROW = re.compile(
    r"^RESULT (\S+)->(\S+) psdu=(27|127) ack=([01]) "
    r"sent=(\d+) ok=(\d+) noack=\d+ busy=(\d+) error=(\d+) "
    r"received=(\d+) bad=(\d+) duplicates=\d+ gaps=\d+\s*$",
    re.MULTILINE,
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--min-rx-percent", type=int, choices=range(1, 101),
                        default=50, metavar="1..100")
    args = parser.parse_args()
    raw = args.log.read_bytes()
    encoding = "utf-16" if raw.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8-sig"
    text = raw.decode(encoding)
    rows = ROW.findall(text)
    ports = sorted({port for row in rows for port in row[:2]})
    if len(ports) != 2 or len(rows) != 8:
        parser.error("Expected one complete eight-trial run with two distinct peers")
    a, b = ports
    expected = {(*direction, size, ack) for direction, size, ack in
                product(((a, b), (b, a)), ("27", "127"), ("0", "1"))}
    if {row[:4] for row in rows} != expected:
        parser.error("Missing or repeated trial")

    functional = bench_receive = qualification = 0
    for tx, rx, size, ack, *counters in rows:
        sent, ok, busy, error, received, bad = map(int, counters)
        if not sent or not 0 <= ok <= sent or received > sent:
            parser.error(f"Inconsistent packet counts for {tx}->{rx}, PSDU {size}, ACK {ack}")
        smoke = received > 0 and not (bad or busy or error) and (ack == "0" or ok > 0)
        bench = received * 100 >= args.min_rx_percent * sent and not (bad or busy or error)
        delivery = smoke and ok * 100 >= 99 * sent and received * 100 >= 99 * sent
        functional += smoke
        bench_receive += bench
        qualification += delivery
        print(f"{tx}->{rx} PSDU={size} ACK={ack} received={received}/{sent} "
              f"tx_ok={ok}/{sent} functional={'pass' if smoke else 'fail'} "
              f"bench_rx={'pass' if bench else 'fail'} "
              f"delivery={'pass' if delivery else 'fail'}")

    print(f"Functional smoke: {functional}/8. Delivery benchmark (99%): {qualification}/8.")
    print(f"Bench receive ({args.min_rx_percent}%): {bench_receive}/8.")
    print("Independent peer and RF timing are outside the scope of this score.")
    return 0 if functional == 8 else 1


if __name__ == "__main__":
    raise SystemExit(main())
