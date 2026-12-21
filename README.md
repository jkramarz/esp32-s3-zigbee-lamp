# ESP32-S3 Zigbee lamp firmware

Mains-powered On/Off lamp firmware for the M5Stack StickS3 (ESP32-S3, 8 MB flash, 8 MB PSRAM). The lamp is an always-listening Zigbee end device (`RxOnWhenIdle=1`) with one Home Automation On/Off endpoint. It runs entirely on-chip under Zephyr: the `zsdr` software IEEE 802.15.4 radio, the Zigbee NWK/APS/ZDO/ZCL stack, and the lamp application. It joins a coordinator (for example Home Assistant ZHA) automatically at startup with fifteen-second retries, toggles locally from the front A button, and keeps its network session across power loss.

This directory is the standalone firmware release, separated from the research repository that produced it (`esp32-c3 Zigbee`, which keeps the goals, implementation plan, and lab notes).

## Layout

| Path | Content |
| --- | --- |
| `zephyr/` | Zephyr application: lamp logic (`zb_bench.c`), radio adapter (`s2_adapter.c`), CCA (`s2_cca.inc`), LCD output (`lamp_display.c`), the StickS3 display overlay, and the staging script `stage_s2.py` |
| `mac/` | Portable IEEE 802.15.4 MAC: receive parsing and filtering, transmit encoding, duplicate suppression, CSMA-CA, and ACK matching, with host vectors |
| `zigbee/` | Portable Zigbee end-device logic: association, On/Off server, ZDO lamp responses, Basic cluster, and parent watch, with host vectors |
| `bench/` | Bench tooling: `zha_image.py` builds and flashes the signed image; `s2_bench.py`, `s34_bench.py`, `s1_interop.py`, `s1_review.py`, and `probe_shell.py` drive the boards over serial; `S1.md` records the radio bench |
| `components/lrwpan` | Frame, FCS, and PHY timing helpers shared by the receive probe and the MAC host vectors |
| `ZHA.md` | ZHA pairing flow, build notes, and open items |
| `deps/zsdr` | The pinned upstream `zsdr` revision the firmware stages into (git submodule) |

## Upstream pins

The firmware is not a standalone Zephyr app: `stage_s2.py` stages the project sources into a `zsdr` checkout and builds it as the zsdr `tests/bench/wpan` application with `-Dwpan_STICKS3_HOME_LAMP=ON`.

- `zsdr` commit `cf3879e4bd3257ceaf2350a79133ed9a63729817`, pinned as the `deps/zsdr` submodule. Its `west.yml` pins `cyber-murmel/zephyr@ddc63b309934e5c6641c38ef9006577ecd22b2a6`, `cyber-murmel/hal_espressif@bc20b3f8bfb02b9d2f010a38e9c4cb36559ab024`, MCUboot, and the remaining modules.
- Zephyr SDK 1.0.1.

`stage_s2.py` checks the zsdr revision and refuses to replace unknown local edits in the files it patches.

## Environment

- A Python virtual environment carrying `west`, `cmake`, `ninja`, `esptool`, and `pyserial`. `zha_image.py` looks for it at `.deps/bench/venv` inside this directory; set the `BENCH_DEPS` environment variable to a directory holding `venv` and `sdk` to override the location.
- Zephyr SDK 1.0.1, expected at `.deps/bench/sdk` (or via `ZEPHYR_SDK_INSTALL_DIR`).
- A space-free west workspace initialized from the zsdr manifest, with its `zsdr` checkout at the pinned revision; `west update` fetches Zephyr, the HAL, MCUboot, and the remaining modules. A space in the workspace path breaks MCUboot's DTS preprocessing.

## Build and flash

From this directory, with the bench venv Python:

```powershell
python bench/zha_image.py build               # stage + MCUboot sysbuild -> signed confirmed image
python bench/zha_image.py flash --port COM14  # write the application slot at 0x20000 and verify
```

The signed confirmed application is `<workspace>/build-zha/wpan/zephyr/zephyr.signed.confirmed.bin`. `zha_image.py` matches boards by USB serial (the board MAC), so COM numbers need not be known in advance. The board must carry the project's MCUboot installation; the NVS session survives the write.

Manual equivalent:

```powershell
python zephyr/stage_s2.py <west-workspace>/zsdr
west build --sysbuild -b m5stack_sticks3/esp32s3/procpu -d build-zha zsdr/tests/bench/wpan -- -Dwpan_STICKS3_HOME_LAMP=ON -Dwpan_CONFIG_IPI_OPTIMIZE=n
```

## Pairing

Open **Add device** in ZHA and power the lamp; it joins on its own and retries every fifteen seconds. The front A button toggles the lamp locally and forces a join attempt only while unassociated. See [ZHA.md](ZHA.md) for the full flow and the `zb` shell commands.

## Host tests

The portable MAC and Zigbee modules carry host vectors that compile the C sources with a host C compiler (GCC with UndefinedBehaviorSanitizer during development):

```sh
python3 zigbee/test_zigbee.py
python3 mac/test_mac_rx.py
```

## Verified status

The dedicated ZHA image completed an over-the-air join, a full ZHA interview, the Trust Center link-key update, and two On/Off cycles against a Home Assistant coordinator; see [ZHA.md](ZHA.md) and the research repository notes. The S1 radio delivery and RF timing gates and S2 production CCA calibration remain open. The prototype stores network security material in unencrypted Zephyr NVS and is not product-qualified.

## License

GPL-3.0-or-later, Copyright (C) 2026 Jakub Kramarz. See [LICENSE](LICENSE)
and [NOTICE](NOTICE). The firmware is a combined work built on the
GPL-3.0-or-later `zsdr` radio and Zigbee stack and links Apache-2.0
Zephyr, Espressif HAL, and MCUboot components; the NOTICE file carries
the upstream attribution and the license-compatibility note.