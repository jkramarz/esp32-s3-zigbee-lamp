# SPDX-License-Identifier: GPL-3.0-or-later
"""Run a private, ephemeral Zigbee Trust Center and lamp test on two StickS3s."""
import argparse
from contextlib import ExitStack
import re
import secrets
from statistics import median
import time
import serial

from s1_interop import ANSI, PROMPT, BenchShell, shell_value
from s2_bench import SAMPLES

P_STATE = re.compile(r"zb role=(\d+) associated=(\d) keyed=(\d) confirmed=(\d) addr=([0-9a-f]+) "
                     r"requests=(\d+) key_sent=(\d+) announce=(\d+) commands=(\d+) on=(\d)")
P_SECURITY = re.compile(r"zb security mic_error=(\d+) replay=(\d+) queue_drop=(\d+) rx_counter=(\d+) "
                        r"responses=(\d+) last_seq=(\d+) last_status=(\d+) attribute=(-?\d+)")
P_CONTROL = re.compile(r"zb control seq=(\d+) send_result=(\d+)")
P_DISPLAY = re.compile(r"zb display applied=(-?\d+) error=(-?\d+) writes=(\d+)")
P_SESSION = re.compile(r"zb session restored=(\d+) storage_error=(-?\d+) tx=(\d+) limit=(\d+) armed=(\d+)")
P_DISCOVER = re.compile(r"zb discover seq=(\d+) send_result=(\d+)")
P_DESCRIPTOR = re.compile(r"zb descriptor cluster=([0-9a-f]+) data=([0-9a-f]+)")
P_FORGET = re.compile("zb session forgotten")

# EUI-64 arrays in Zigbee wire order for these two known StickS3 boards.
EUI_LAMP = "806bdafffe1d0470"
EUI_TC = "68ade1fffeb1e87c"


def calibrate(board, short_addr):
    board.configure(25, 0x5D72, short_addr, -10)
    board.command("wpan set lo below")
    maxima = []
    for _ in range(5):
        sample = board.command("s2 probe 16", SAMPLES, prompt_after=True)
        if int(sample[3]):
            raise RuntimeError(f"{board.port}: CCA error during calibration")
        maxima.append(int(sample[5]))
    threshold = max(-100, min(0, int(median(maxima)) + 6))
    board.command(f"s2 threshold {shell_value(threshold)}", re.compile("s2 CCA threshold"),
                  prompt_after=True)


def provision(board, role, eui, peer, secret, armed=False):
    # Suppress the terminal echo as well as host logging before sending the
    # fresh key. Never print the raw response to this command.
    board.command("shell echo off")
    board.console.reset_input_buffer()
    action = "arm" if armed else "start"
    command = f"zb {action} {role} {eui} {peer} {secret}\r".encode("ascii")
    # The Zephyr USB shell has a small RX ring. Pace the provisioning line
    # so the final argument and carriage return arrive intact.
    for offset in range(0, len(command), 12):
        board.console.write(command[offset:offset + 12])
        time.sleep(0.01)
    deadline = time.monotonic() + 4
    raw = bytearray()
    while time.monotonic() < deadline:
        raw.extend(board.console.read(board.console.in_waiting or 1))
        output = ANSI.sub("", raw.decode(errors="replace"))
        if "zb started role=" in output and PROMPT.search(output):
            print(f"{board.port}: {role} provisioned", flush=True)
            return
    raise RuntimeError(f"{board.port}: {role} provisioning failed (response redacted)")


def status(board):
    board.command("zb status", P_SECURITY, prompt_after=True)
    state = P_STATE.search(board.last_output)
    security = P_SECURITY.search(board.last_output)
    if state is None or security is None:
        raise RuntimeError(f"{board.port}: incomplete state")
    fields = ("role", "associated", "keyed", "confirmed", "addr", "requests",
              "key_sent", "announce", "commands", "on")
    result = {key: int(value, 16 if key == "addr" else 10)
              for key, value in zip(fields, state.groups())}
    result.update(zip(("mic_error", "replay", "queue_drop", "rx_counter", "responses",
                       "seq", "status", "attribute"), map(int, security.groups())))
    display = P_DISPLAY.search(board.last_output)
    if display:
        result.update(zip(("display", "display_error", "display_writes"), map(int, display.groups())))
    session = P_SESSION.search(board.last_output)
    if session:
        result.update(zip(("restored", "storage_error", "tx", "limit", "armed"),
                          map(int, session.groups())))
        if result["storage_error"]:
            raise RuntimeError(f"{board.port}: session storage error {result['storage_error']}")
    return result


def wait_for(predicate, seconds, description):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        result = predicate()
        if result:
            return result
        time.sleep(0.15)
    raise RuntimeError(description)


def verify_attribute(tc, expected):
    for _ in range(4):
        before = status(tc)["responses"]
        command = tc.command("zb control read", P_CONTROL, prompt_after=True)
        seq = int(command[1])
        def matched():
            observed = status(tc)
            return observed["responses"] > before and observed["seq"] == seq
        try:
            wait_for(matched, 1, "No authenticated attribute response")
        except RuntimeError as err:
            if str(err) != "No authenticated attribute response":
                raise
            continue
        observed = status(tc)
        if observed["status"] != 0 or observed["attribute"] != expected:
            raise RuntimeError(f"Authenticated OnOff attribute was {observed['attribute']}, expected {expected}")
        return
    raise RuntimeError("Lamp never returned an authenticated attribute response")


def verify_display(lamp, expected, previous_writes):
    def painted():
        status_now = status(lamp)
        if status_now.get("display_error", 0):
            raise RuntimeError(f"Display driver error {status_now['display_error']}")
        return (status_now.get("display") == expected and
                status_now.get("display_writes", 0) > previous_writes)

    wait_for(painted, 3, f"LCD did not apply OnOff={expected}")
    print(f"PASS LCD: driver applied OnOff={expected}", flush=True)


def verify_discovery(tc):
    expected_replies = {
        "node": (0x8002, "00020002408c0000525200002c520000"),
        "active": (0x8005, "0002000101"),
        "simple": (0x8004, "0002000a01040100010001060000"),
        "invalid": (0x8004, "82020000"),
    }
    for kind, (cluster, payload) in expected_replies.items():
        for _ in range(4):
            seq = int(tc.command(f"zb discover {kind}", P_DISCOVER, prompt_after=True)[1])
            deadline = time.monotonic() + 1
            while time.monotonic() < deadline:
                status(tc)
                reply = P_DESCRIPTOR.search(tc.last_output)
                if reply and int(reply[1], 16) == cluster and int(reply[2][:2], 16) == seq:
                    if reply[2][2:] != payload:
                        raise RuntimeError(f"{kind}: unexpected authenticated descriptor {reply[2]}")
                    break
                time.sleep(0.1)
            else:
                continue
            print(f"PASS authenticated ZDO {kind} descriptor response", flush=True)
            break
        else:
            raise RuntimeError(f"No authenticated ZDO {kind} response")


def reboot(board):
    board.console.write(b"kernel reboot cold\r")
    board.console.flush()
    time.sleep(0.5)
    board.console.close()
    def reopen():
        try:
            board.console.open()
        except serial.SerialException:
            return False
        return True
    wait_for(reopen, 15, f"{board.port} did not return after reboot")
    # A returned USB port can precede command processing.
    time.sleep(0.5)
    board.command("")


def verify_restore(lamp, tc, display):
    before = status(lamp)
    reboot(lamp)
    restored = status(lamp)
    if not restored["restored"] or not restored["keyed"] or restored["tx"] != before["limit"]:
        raise RuntimeError("Lamp did not skip its previous counter reservation on restore")
    if restored["rx_counter"] != before["rx_counter"] or restored["on"]:
        raise RuntimeError("Lamp did not restore receive protection and the power-on Off state")
    for _ in range(4):
        tc.command("zb replay", re.compile(r"zb replay send_result=(\d+)"), prompt_after=True)
        if status(lamp)["replay"]:
            break
    else:
        raise RuntimeError("The lamp did not report rejection of pre-reboot ciphertext")
    verify_attribute(tc, 0)
    if status(tc)["rx_counter"] <= before["limit"]:
        raise RuntimeError("First authenticated response reused the previous counter reservation")
    if display:
        verify_display(lamp, 0, 0)
    print("PASS lamp reboot: restored network, skipped old TX reservation and rejected old ciphertext",
          flush=True)
    before = status(tc)
    reboot(tc)
    restored = status(tc)
    if not restored["restored"] or restored["tx"] != before["limit"]:
        raise RuntimeError("Trust Center failed to restore with a fresh TX reservation")
    verify_attribute(tc, 0)
    if status(lamp)["rx_counter"] <= before["limit"]:
        raise RuntimeError("Trust Center reused its previous counter reservation")
    print("PASS coordinator reboot: authenticated read after radio and counter restore", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--lamp", default="COM5")
    parser.add_argument("--tc", default="COM14")
    parser.add_argument("--display", action="store_true", help="Require the lamp LCD to update")
    parser.add_argument("--button", action="store_true", help="Wait for KEY1 to start association")
    parser.add_argument("--reset-test", action="store_true", help="Verify restore, forget and fresh join")
    parser.add_argument("--keep-running", action="store_true", help="Leave both bench radios active")
    args = parser.parse_args()
    if args.lamp.casefold() == args.tc.casefold():
        parser.error("lamp and Trust Center must be different ports")
    with ExitStack() as stack:
        lamp = BenchShell(args.lamp, stack)
        tc = BenchShell(args.tc, stack)
        if not args.keep_running:
            stack.callback(lamp.cleanup)
            stack.callback(tc.cleanup)
        for board in (lamp, tc):
            board.command("zb forget", P_FORGET, prompt_after=True)
        calibrate(tc, 0)
        calibrate(lamp, 0xFFFE)
        secret = secrets.token_hex(16)
        provision(tc, "tc", EUI_TC, EUI_LAMP, secret)
        provision(lamp, "lamp", EUI_LAMP, EUI_TC, secret, armed=args.button)
        del secret

        if args.button:
            armed = status(lamp)
            if not armed["armed"] or armed["associated"] or armed["requests"]:
                raise RuntimeError("Lamp did not wait for KEY1")
            print("READY: Press the lamp's KEY1 now", flush=True)
            wait_for(lambda: not status(lamp)["armed"], 300, "Timed out waiting for KEY1")
            print("PASS KEY1: physical press triggered association", flush=True)
        wait_for(lambda: status(tc)["confirmed"], 22, "No authenticated device announcement")
        joined = status(lamp)
        if not (joined["associated"] and joined["keyed"] and joined["addr"] == 2):
            raise RuntimeError("Lamp did not install the transported key")
        print("PASS secure join: association, APS Transport Key, authenticated NWK Device Announce", flush=True)
        verify_discovery(tc)

        verify_attribute(tc, 0)
        if args.display:
            verify_display(lamp, 0, 0)
        for label, command, expected in (("On", 1, 1), ("Off", 0, 0), ("Toggle", 2, 1)):
            before = status(lamp)
            tc.command(f"zb control {command}", P_CONTROL, prompt_after=True)
            wait_for(lambda: status(lamp)["commands"] > before["commands"], 2, f"{label} never reached the lamp")
            verify_attribute(tc, expected)
            if args.display:
                verify_display(lamp, expected, before.get("display_writes", 0))
            print(f"PASS {label}: authenticated read returned {expected}", flush=True)

        before = status(lamp)
        for _ in range(4):
            tc.command("zb control 2 badmic", P_CONTROL, prompt_after=True)
            if status(lamp)["mic_error"] > before["mic_error"]:
                break
        else:
            raise RuntimeError("Corrupt-MIC test frame never reached the security handler")
        verify_attribute(tc, 1)
        if status(lamp)["commands"] != before["commands"]:
            raise RuntimeError("Corrupt command reached the application")
        print("PASS corrupt MIC rejected; OnOff remained on", flush=True)

        before = status(lamp)
        for _ in range(4):
            tc.command("zb replay", re.compile(r"zb replay send_result=(\d+)"), prompt_after=True)
            if status(lamp)["replay"] > before["replay"]:
                break
        else:
            raise RuntimeError("Replay frame never reached the duplicate-counter check")
        verify_attribute(tc, 1)
        if status(lamp)["commands"] != before["commands"]:
            raise RuntimeError("A replayed Toggle reached the application")
        if args.display and status(lamp).get("display_writes") != before.get("display_writes"):
            raise RuntimeError("A replay unexpectedly repainted the display")
        print("PASS authenticated replay rejected; OnOff remained on", flush=True)
        if args.reset_test:
            verify_restore(lamp, tc, args.display)
            for board in (lamp, tc):
                board.command("zb forget", P_FORGET, prompt_after=True)
                reboot(board)
                if status(board)["role"]:
                    raise RuntimeError(f"{board.port}: forgotten session reappeared")
            calibrate(tc, 0)
            calibrate(lamp, 0xFFFE)
            secret = secrets.token_hex(16)
            provision(tc, "tc", EUI_TC, EUI_LAMP, secret)
            provision(lamp, "lamp", EUI_LAMP, EUI_TC, secret)
            del secret
            wait_for(lambda: status(tc)["confirmed"], 22, "Fresh join after reset failed")
            verify_attribute(tc, 0)
            print("PASS local forget, reboot and fresh authenticated join", flush=True)


if __name__ == "__main__":
    main()
