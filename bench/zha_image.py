# SPDX-License-Identifier: GPL-3.0-or-later
"""Build and flash the ZHA lamp image on a StickS3 (ESP32-S3, Zephyr).

Two subcommands, run with the bench venv python (it carries west, CMake,
Ninja and esptool):

    .deps\\bench\\venv\\Scripts\\python.exe bench/zha_image.py build
    .deps\\bench\\venv\\Scripts\\python.exe bench/zha_image.py flash --port COM14

The bench dependencies (venv and SDK) default to `.deps/bench` inside this
directory; set the `BENCH_DEPS` environment variable to point elsewhere.

build stages the project sources into the pinned zsdr checkout (a space in
the workspace path breaks MCUboot's DTS preprocessing, so the workspace
defaults to the space-free %LOCALAPPDATA% copy) and
runs the MCUboot sysbuild for m5stack_sticks3/esp32s3/procpu with the
home-lamp option. The signed confirmed application is the flashable
artifact.

flash restarts the board into the ROM download mode with the firmware's own
"download" shell command (the app must be running and reachable on the
console port), writes the application slot at 0x20000 with esptool using
the flags proven on this bench, and waits for the board to return to its
application console. Boards are matched by their USB serial number, which
is the board MAC, so the ROM and application ports can be told apart
without hard-coded COM numbers. The NVS session survives the write.
"""
import argparse
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import time

try:
    import serial
    from serial.tools import list_ports
except ImportError:  # Re-exec with the bench venv, which carries pyserial.
    _HERE = Path(__file__).resolve().parent
    _DEPS = Path(os.environ.get("BENCH_DEPS", str(_HERE.parents[1] / ".deps" / "bench")))
    _VENV_PY = _DEPS / "venv" / "Scripts" / "python.exe"
    if _VENV_PY.is_file() and Path(sys.executable).resolve() != _VENV_PY.resolve():
        os.execv(str(_VENV_PY), [str(_VENV_PY), str(Path(__file__).resolve()), *sys.argv[1:]])
    raise SystemExit("pyserial is required; run with .deps\\bench\\venv\\Scripts\\python.exe")

REPO = Path(__file__).resolve().parents[1]
DEPS = Path(os.environ.get("BENCH_DEPS", str(REPO / ".deps" / "bench")))
VENV = DEPS / "venv"
SDK = DEPS / "sdk"
DEFAULT_WORKSPACE = Path(os.environ.get("LOCALAPPDATA", "")) / "Temp" / "sticks3-zephyr-build"
BOARD = "m5stack_sticks3/esp32s3/procpu"
APP_VID_PID = (0x2FE3, 0x0005)  # Application console (CDC-ACM), serial = board MAC.
ROM_VID_PID = (0x303A, 0x1001)  # ROM download mode on the USB-Serial-JTAG.
IMAGE_REL = Path("build-zha") / "wpan" / "zephyr" / "zephyr.signed.confirmed.bin"


def workspace(args) -> Path:
    path = Path(args.workspace) if args.workspace else DEFAULT_WORKSPACE
    if " " in str(path):
        raise SystemExit(f"Workspace path contains a space, which breaks MCUboot's DTS "
                         f"preprocessing: {path}")
    if not (path / "zsdr").is_dir():
        raise SystemExit(f"Workspace has no zsdr checkout: {path}")
    return path


def build(args):
    ws = workspace(args)
    stage = [sys.executable, str(REPO / "zephyr" / "stage_s2.py"), str(ws / "zsdr")]
    print(">", " ".join(stage), flush=True)
    subprocess.run(stage, check=True)
    env = dict(os.environ)
    env["PATH"] = str(VENV / "Scripts") + os.pathsep + env.get("PATH", "")
    env["ZEPHYR_SDK_INSTALL_DIR"] = str(SDK)
    west = [sys.executable, "-m", "west", "build", "--sysbuild", "-b", BOARD,
            "-d", "build-zha", "zsdr/tests/bench/wpan", "--",
            "-Dwpan_STICKS3_HOME_LAMP=ON", "-Dwpan_CONFIG_IPI_OPTIMIZE=n"]
    print("> west build --sysbuild ... (workspace: %s)" % ws, flush=True)
    subprocess.run(west, cwd=ws, env=env, check=True)
    image = ws / IMAGE_REL
    if not image.is_file():
        raise SystemExit(f"Build produced no signed image: {image}")
    digest = hashlib.sha256(image.read_bytes()).hexdigest().upper()
    print(f"{image}\n{image.stat().st_size} bytes, SHA-256 {digest}")


def find_port(vid, pid, mac, timeout):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        for port in list_ports.comports():
            identity = (port.serial_number or "").replace(":", "").upper()
            if (port.vid, port.pid, identity) == (vid, pid, mac):
                return port.device
        time.sleep(0.25)
    return None


def flash(args):
    ws = workspace(args)
    image = Path(args.image) if args.image else ws / IMAGE_REL
    if not image.is_file():
        raise SystemExit(f"No signed image at {image}; run the build subcommand first")
    digest = hashlib.sha256(image.read_bytes()).hexdigest().upper()
    print(f"Flashing {image.stat().st_size} bytes, SHA-256 {digest}")

    mac = None
    for port in list_ports.comports():
        if port.device == args.port and (port.vid, port.pid) == APP_VID_PID:
            mac = (port.serial_number or "").replace(":", "").upper()
            break
    if not mac:
        raise SystemExit(f"{args.port} is not the application console "
                         f"({APP_VID_PID[0]:04x}:{APP_VID_PID[1]:04x}, serial = board MAC)")
    print(f"{args.port}: board {mac} on the application console")

    with serial.Serial(args.port, 115200, timeout=0.1) as console:
        console.write(b"\rdownload\r")
        console.flush()
        time.sleep(0.1)
    rom = find_port(*ROM_VID_PID, mac, 20)
    if rom is None:
        raise SystemExit(f"Board {mac} did not enumerate as the ROM download port "
                         f"({ROM_VID_PID[0]:04x}:{ROM_VID_PID[1]:04x})")
    print(f"{rom}: matched {mac} in ROM download mode", flush=True)

    subprocess.run(
        [sys.executable, "-m", "esptool", "--chip", "esp32s3", "--port", rom,
         "--baud", "921600", "--after", "watchdog-reset", "write-flash", "-u",
         "--flash-mode", "dio", "--flash-freq", "80m", "--flash-size", "8MB",
         "0x20000", str(image)],
        check=True,
    )
    back = find_port(*APP_VID_PID, mac, 30)
    if back is None:
        raise SystemExit(f"Board {mac} did not return to the application console")
    print(f"{back}: returned to the application console", flush=True)

    if not args.no_verify:
        time.sleep(2.0)  # Let the app finish booting before the status query.
        with serial.Serial(back, 115200, timeout=0.1) as console:
            console.write(b"\rzb status\r")
            end = time.monotonic() + 3.0
            while time.monotonic() < end:
                data = console.read(4096)
                if data:
                    sys.stdout.write(data.decode("utf-8", errors="replace"))
                    sys.stdout.flush()
        print()


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    build_parser = sub.add_parser("build", help="Stage and build the signed image")
    build_parser.add_argument("--workspace", help="west workspace (default: the "
                                                  "space-free %LOCALAPPDATA% copy)")
    build_parser.set_defaults(func=build)
    flash_parser = sub.add_parser("flash", help="Flash the board and verify it returns")
    flash_parser.add_argument("--port", default="COM14",
                              help="Application console port (default: COM14)")
    flash_parser.add_argument("--image", help="Signed image to flash (default: the "
                                              "workspace build-zha output)")
    flash_parser.add_argument("--workspace", help="west workspace holding the default image")
    flash_parser.add_argument("--no-verify", action="store_true",
                              help="Skip the final zb status query")
    flash_parser.set_defaults(func=flash)
    args = parser.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
