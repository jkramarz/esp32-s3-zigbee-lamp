# StickS3 lamp for Home Assistant ZHA

The ZHA build uses the StickS3 LCD as the lamp. The lamp joins a Zigbee PRO coordinator within direct radio range automatically at startup; the front A button toggles the lamp locally. The lamp uses the standard initial Trust Center link key and requests a new link key after it receives the network key. The coordinator needs to allow standard joining. [Zigbee security specification](https://csa-iot.org/wp-content/uploads/2023/04/05-3474-23-csg-zigbee-specification-compressed.pdf#page=41)

## Pair with ZHA

1. Keep the lamp near the ZHA coordinator. In Home Assistant, open **Settings → Connectivity → Zigbee → Add device**. [ZHA commissioning documentation](https://www.home-assistant.io/integrations/zha/#adding-devices)
2. Power the lamp. It starts a join attempt about one second after boot, when no session has been restored, and retries every fifteen seconds until it pairs. Keep **Add device** open: the attempts are short (20 s each), and ZHA answers association requests only while its permit-join window is open. The LCD blinks slowly while scanning for a network and fast while associating; one brief solid flash marks success, then the display returns to the lamp state. ZHA should interview **StickS3 OnOff Lamp** and create a light entity.

A short press of the front A button toggles the lamp on and off, associated or not, and the display follows; the lamp boots with the display Off. A long press while unassociated forces an immediate join attempt instead of waiting for the next retry. While associated the button does not start a join: parent loss is handled by the automatic rejoin path. `zb forget` clears the local network session and re-arms the automatic attempts.

`zb status` shows pairing readiness, association, key installation, link-key update, and the auto-join deadline and attempt count over USB. The `zb home` line adds `target_fail` (consecutive silent direct attempts) and `scan` (whether the next attempt is a scan); the `zb discovery` line adds `candidate` (the last scan candidate PAN, `0000` when none). Remove an existing device entry in ZHA before commissioning again. The device's outbound security counter high-water mark is retained.

With a configured coordinator, each join attempt targets direct association on the saved channel and PAN. Without a configured coordinator, it scans channels 11–26. Use `zb target <channel> <PAN> <coordinator EUI in wire order>` to store a target on an idle lamp. Use `zb target clear` to return to scanning when moving the lamp to another network. Both commands survive reboot.

After three consecutive direct attempts with zero association responses, automatic attempts fall back to the channels 11–26 beacon scan instead of retrying the stale target. A coordinator discovered by scan joins automatically only when its EUI matches the saved target EUI; the saved target (channel, PAN, coordinator EUI) is then refreshed so later direct attempts work again. A coordinator with a different EUI is not joined: its PAN is recorded and reported, and the user confirms it with `zb target`. With no saved target there is no trust check and the lamp joins any coordinator its scan finds. Setting a target, clearing the target, or `zb forget` resets the failure state; the lamp's `responses` counter counts trusted MAC association responses, so only total silence counts toward the fallback.

On the first board (COM5) the observed ZHA coordinator transmitted no beacons, so the scan fallback could not rediscover it; the second board (COM14) heard beacons on the coordinator channel and completed a scan-discovery join, so the beacon behaviour appears board-dependent. Keep the saved target, or set one with `zb target` after moving networks.

The COM14 lamp appears in ZHA as `7c:e8:b1:ff:fe:e1:ad:68`. The first over-the-air join installed the network key. On the second join, zigpy registered that IEEE address and retried the Node Descriptor request without a response. The updated image polls its parent after one second and every second for the first 90 seconds after key installation. On `zb rx`, `zdo` counts authenticated descriptor requests that produced a reply payload. A subsequent fresh join at `0x0A18` passed the interview. ZHA created `light.sticks3_onoff_lamp`, and the board reported that the Trust Center link-key update completed.

## Firmware

Stage the local additions into the pinned zsdr checkout and build the dedicated image from the west workspace. The zsdr revision is pinned in the `deps/zsdr` submodule; the workspace checkout must be at the same revision.

```powershell
python zephyr/stage_s2.py <west-workspace>/zsdr
west build --sysbuild -b m5stack_sticks3/esp32s3/procpu -d build-zha zsdr/tests/bench/wpan -- -Dwpan_STICKS3_HOME_LAMP=ON -Dwpan_CONFIG_IPI_OPTIMIZE=n
```

`bench/zha_image.py` wraps the staging, the MCUboot sysbuild, and the application-slot flash in one command (see its docstring). A space in the workspace path breaks MCUboot's DTS preprocessing, so build from a space-free workspace such as `%LOCALAPPDATA%\Temp\sticks3-zephyr-build`.

The signed, confirmed application is `build-zha/wpan/zephyr/zephyr.signed.confirmed.bin`. It belongs at `0x20000` on a StickS3 with the project's existing MCUboot installation. COM14 is unnecessary for ZHA operation. Keep the original flash backup in an ignored local path.

The endpoint advertises Home Automation On/Off Light with Basic and On/Off servers. It supports Zigbee Device Announce, Node, Active Endpoint and Simple Descriptor responses, Basic manufacturer and model reads, On/Off/Toggle, OnOff readback and OnOff reporting to a bound coordinator endpoint. Router-parent joining, network-key rotation, over-the-air verification of automatic parent recovery, and device certification remain open. The prototype stores network security material in unencrypted Zephyr NVS. [CSA Zigbee specification](https://csa-iot.org/wp-content/uploads/2023/04/05-3474-23-csg-zigbee-specification-compressed.pdf)
