# SPDX-License-Identifier: GPL-3.0-or-later
"""Compile the portable association and On/Off functions with strict checks."""
import os
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent

with tempfile.TemporaryDirectory() as tmp:
    executable = Path(tmp) / "zigbee-test"
    sources = ("test_zigbee.c", "association.c", "onoff.c", "parent_watch.c",
               "zdo_lamp.c", "zcl_basic.c",
               "../mac/mac_tx.c", "../mac/mac_rx.c")
    subprocess.run(
        [os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra", "-Werror",
         "-pedantic", "-fsanitize=undefined", "-fno-sanitize-recover=all",
         "-I", str(HERE.parent / "mac"),
         *(str(HERE / source) for source in sources), "-o", str(executable)],
        check=True,
    )
    subprocess.run([executable], check=True)
