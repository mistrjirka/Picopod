# Picopod T-Watch S3

This review branch targets the owner's 433 MHz boards at 433.425 MHz, SF8,
BW125, CR4/7 and −5 dBm requested output. Check antenna, power and airtime
before deployment. The standard app has no automatic duty limit. The bench
uses a separate sync word, serial control and bounded transmissions. Its
[hardware results](https://github.com/mistrjirka/DTProtocol/tree/bench/433-hardware-20261211/bench)
do not certify this app or storage migration.

Picopod firmware for the LilyGo T-Watch S3, using DTProtocol v4 over the
on-board SX1262 and a BLE gateway for phone/laptop access.

## Watch UI

Swipe horizontally between four pages:

1. **Home** — time/date, battery or USB state, BLE state, steps, sensor
   temperature, route count and the latest message or delivery event.
2. **Messages** — select a reachable node and send one of five useful quick
   messages. Arbitrary text is available through the BLE client in DTProtocol.
3. **Mesh** — complete reachable-node table, next hop, distance, manual refresh
   and the startup-calibrated channel-noise range without retuning the live radio.
4. **Settings** — brightness, screen timeout, message vibration, immediate
   screen-off and live radio/BLE diagnostic counters.

A short power-button press toggles the display. A long press saves pending
settings and powers down. Touch, double-tap motion and incoming messages wake the
screen. Turning the screen off does **not** suspend LoRa or BLE.

## Reliability and ownership

- All LVGL calls run in the Arduino loop; radio/BLE callbacks post bounded events.
- The LVGL draw-buffer size is passed in pixels, while PSRAM allocation uses
  bytes, preventing the old RGB565 buffer overrun.
- Settings writes are debounced to reduce flash wear.
- Wi-Fi and unused audio/IR/FFT libraries are removed.
- Filesystem mounting/automatic formatting is removed because the UI has no
  filesystem assets.
- The BLE bridge honors the negotiated ATT MTU, fragments lazily and serializes
  DTProtocol access through the main loop.

## Radio profile

The watch and Heltec node use the same private LoRa PHY:

```text
EU433 channel 2 (433.425 MHz), SF8, BW125, CR 4/7, private sync word
```

Default node ID is 3. Override `PICOPOD_NODE_ID` when building another device. Protocol identity and advertised route bounds are persisted before startup.

Every node in one mesh needs a distinct ID in `1..65535`. Set
`-DPICOPOD_NODE_ID=<id>` in the PlatformIO build flags for additional devices.

## Build

```bash
pio run -e twatch-s3
```

## Vendor update

The local T-Watch library was reviewed against official S3 upstream commit
`9884d62113cd2f7aa77cd179c346b9017eb08301`. See
[`lib/LilyGoWatchLocal/UPSTREAM.md`](lib/LilyGoWatchLocal/UPSTREAM.md) for the
incorporated fixes, retained Picopod changes and dependency boundary.

A dedicated send-completion mailbox prevents incoming message bursts from
discarding delivery status and leaving the Send button disabled. Settings
writes are retried after storage failure. Boot identity storage failure stops
protocol startup.

## Durable protocol state

The firmware stores the local destination generation and the minimum route
metrics this node has advertised. It restores these safety bounds before
processing mesh traffic. Live routes are rediscovered after boot.

A boot increments and saves the restored generation. Runtime generation or
advertised-bound changes are saved before publication. Unchanged snapshots do
not write. Invalid checksums, failed reads, or failed boot writes stop startup.
A runtime write failure prevents the corresponding protocol state from being
published and is counted in diagnostics.

The blob limit is 4096 bytes: a 14-byte header/checksum plus five bytes per
destination permits 816 remembered destination bounds. The state intentionally
retains bounds for destinations that disappear. Exceeding capacity rejects the
write rather than discarding loop-prevention history.

### First upgrade from the old boot-counter firmware

Power off the whole mesh before the first upgrade, update all participating
nodes, then start the mesh. The old format has no saved route bounds to restore.
Do not migrate one relay while its neighbors continue to use their old routes.
The legacy boot counter is preserved and incremented. Erasing saved state or
restoring an older backup requires the same whole-mesh reset procedure.

The diagnostic storage counters show successful save calls / failed runtime
protocol save attempts since boot. Successful calls include boot saves and can
include a no-op save that did not erase flash. The failure counter excludes
boot/provisioning errors, which are printed before normal diagnostics start.
These counters do not measure physical erase cycles or message delivery.

ESP32 stores one checksummed `routing-state` blob in the `dtpk` NVS namespace.
NVS provides the platform storage layer. Actual flash latency and power-cut
recovery still require a device test. The watch diagnostics label is `NVS`;
the headless node uses `state`. Both show successful writes/failures.

Build measurements, reviewed source versions and remaining device checks are in
[DEVICE_AUDIT.md](DEVICE_AUDIT.md).
