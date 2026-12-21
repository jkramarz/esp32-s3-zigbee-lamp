# StickS3 S2 bench firmware

Both StickS3s run the pinned zsdr WPAN app with the S2 and Zigbee bench additions. COM5 is the lamp and COM14 the Trust Center. `stage_s2.py` overlays the local bench and driver code into a matching zsdr checkout in the west workspace. It checks the upstream revision and refuses to replace unknown changes to the patched files.

```powershell
python zephyr/stage_s2.py <west-workspace>/zsdr
# From the west workspace, with the pinned Zephyr SDK active
west build --sysbuild -b m5stack_sticks3/esp32s3/procpu -d build-wpan zsdr/tests/bench/wpan
# From the project root, using Python with pyserial
python bench/s2_bench.py --lamp COM5 --peer COM14
# Reset the private test session and wait for the lamp's front A button
python bench/s34_bench.py --lamp COM5 --tc COM14 --button --display --reset-test
```

The Zephyr driver appends and checks the FCS and owns immediate ACK processing. The adapter parses delivered MPDUs, filters by short destination, drops retries from its delivery counter and uses the portable CSMA-CA policy for direct transmissions. It reuses the same MPDU and sequence when the driver reports a missing ACK. This is a raw test application with a private bench PAN.

CCA takes 512 filtered samples at 4 MS/s, covering 128 µs of channel energy. The detector uses a relative dBFS threshold and a separate assessment per CSMA-CA attempt. The test calibrates against five idle blocks at a fixed receive gain, verifies a separate idle interval, and compares against a burst from the peer. The driver temporarily pauses the RX ring for each assessment. The prototype does not implement a calibrated dBm or RSSI mapping, continuous CCA, or the Zephyr energy-scan API.

Use LO below the channel for this test. The stock transmit template places its signal 4 MHz above the LO. An LO-above run can appear to work between two identical RX paths through aliasing and does not establish on-channel transmission. The older LO-above S1 results should be treated as bench exchange only.

The test verifies real clear and busy observations, addressed receive delivery, an acknowledged send, exhaustion after four attempts to an absent peer, and a forced-busy case with five CCA checks and zero transmissions. For RF work, verify the channel is clear before sending a finite burst. The script turns both receivers off after the run.

The private Zigbee test expects the current build on both boards. The session journal uses `0x7d0000–0x7fffff` on the 8 MiB StickS3 flash. Keep the existing bootloader and original firmware backups. The signed, confirmed application slot starts at `0x20000`. See the [Zigbee bench](../zigbee/README.md) for the button, restore and reset behavior.
