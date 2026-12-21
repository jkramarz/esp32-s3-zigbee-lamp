# Portable MAC

`mac_rx.c` parses the legacy IEEE 802.15.4 headers used in the initial Zigbee profile. It exposes addresses, sequence number, frame-pending and ACK request flags, and a view of the payload. The addressed-frame filter is for joined-device data and MAC commands. Beacons and ACKs are parsed for their respective scan and transmit paths. Those paths still need integration.

Feed the parser an MPDU after the driver has validated and removed the FCS. With the Zephyr network-packet path the driver can provide that boundary. The zsdr raw PHY callback can include the FCS, so confirm the callback contract and remove it once in the adapter. Keep the driver's own immediate ACK path in charge of transmission. The helper describes the expected addressed-frame decision for testing it. It does not emit an ACK. Enhanced MAC frames and MAC-layer security return `MAC_RX_UNSUPPORTED`. Zigbee NWK or APS security remains higher in the stack.

- `mac_tx.c` encodes addressed legacy data and command MPDUs, including polls and the separate source PAN used during association. The driver adds the FCS.
- `mac_ack.c` matches legacy ACKs by sequence and completion time, including timer wrap and the frame-pending bit. Use it when the adapter receives ACK events directly. If the driver owns ACK matching, use its completion result.
- `mac_csma.c` runs unslotted CSMA-CA and bounded ACK retries through injected radio and timing callbacks. Each retry starts a fresh backoff and reuses the same MPDU and sequence. A real CCA implementation is still needed before the Zephyr application can use it over the air. [IEEE 802.15.4 MAC reference](https://people.ece.ubc.ca/edc/7860/data/802.15.4-2006.pdf)
- `mac_dedup.c` suppresses another application delivery when a peer retries its latest data or command frame after losing the ACK. The cache uses the source PAN, address and sequence with bounded expiry. The driver still ACKs the retransmission. This matters for Zigbee Toggle, which would otherwise run twice if both copies reached the application.

## Host tests

From the project directory with Python and a C compiler with UndefinedBehaviorSanitizer support:

```sh
python3 mac/test_mac_rx.py
python3 mac/test_mac_rx.py --capture <path-to-receive-capture>.pcap
```

Both commands run the receive, transmit, ACK, CSMA and duplicate suppression suites. The optional capture replay validates each exported record's FCS and checks parser totals against the private channel-15 capture. The fixtures also cover short and extended addresses, PAN compression, truncation, broadcast, maximum frame length, stale and late ACKs, retry exhaustion, duplicate expiry and cache eviction.
