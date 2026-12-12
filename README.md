# Picopod T-Watch S3

This firmware targets 433 MHz boards at 433.425 MHz, SF8,
BW125, CR4/7 and −5 dBm requested output. Check antenna, power and airtime
before deployment. The EU433 default is 30% at all power settings. Queued link ACKs are enabled.
Use the 10% override if required by the radiated power and local rules. The bench
uses a separate sync word, serial control and bounded transmissions. Its
[hardware results](https://github.com/mistrjirka/DTProtocol/tree/bench/433-hardware-20261211/bench)
do not certify this app or storage migration.

Picopod firmware for the LilyGo T-Watch S3, using DTProtocol v4 over the
on-board SX1262 and a BLE gateway for phone/laptop access.

## Watch UI

Swipe horizontally between six pages.

1. **Home** shows local time, battery, BLE, steps, role and peers. Tap the time
   to edit the clock. Tap the network or message row for a shortcut.
2. **Messages** sends a preset with end-to-end acknowledgment. A lost
   destination clears the selection. Use the BLE client for arbitrary text.
3. **Routes** lists destinations, next hop and distance. Tap a row to choose
   the recipient. Tables refresh while visible, including up to 255 routes.
4. **Network** switches between mobile endpoint and transit relay. The
   endpoint withdraws advertised transit routes. Allow time for other nodes
   to learn the change. The existing watch discovery cadence stays mobile.
   Watch edits persist after a short debounce. Phone role overrides last
   until restart. Details shows startup noise, BLE and storage diagnostics.
5. **Wi-Fi hotspot** shares this node with a phone or laptop. Enable it,
   reveal the password, join `Picopod-6` and open `http://10.77.6.1/`.
   The dashboard shows the address on which your client can host a server.
   Substitute your node number for 6 on other watches.
6. **Display & power** controls brightness, timeout, vibration and offline sleep.

For Linux USB tethering, run `sudo python3 lib/DTProtocol/tools/mesh_usb.py /dev/ttyACM0`
with pyserial and iproute2 installed. See the [mesh IP guide](lib/DTProtocol/docs/MESH_IP.md)
for addresses, network limits and a working web server example. The network
is local and intended for trusted peers. Wi-Fi starts off after a reset.

## Power and time

A short side-key press toggles the display. A long key press requests shutdown.
The default screen timeout is 30 seconds. Standby stops LVGL refresh and
periodic sensor reads, puts touch into monitor mode and runs at 80 MHz.
LoRa and BLE keep running. Touch, double tap or a message wakes the display.

Hold **Hold for offline sleep** to suspend the watch. This disconnects the
mesh, interrupts transit traffic and stops step counting. Finish traffic
and disconnect BLE, Wi-Fi and USB tethering first. Use a short side-key press to wake and rejoin.
The network must discover routes again. A low PMU interrupt pin or failure
to arm wakeup prevents sleep. USB charge events do not wake offline sleep.

The PCF8563 retains local wall time. Correct it after a timezone or daylight
saving change. A low voltage flag, stopped clock, invalid calendar or I2C
error suppresses the time display. A plausible date can still be stale.
The AXP2101 backup charger stays enabled at the board default of 3300 mV.
That register reports a configured target. It cannot measure cell charge.

USB serial at 115200 accepts newline-terminated `status`, `screen off`,
`screen on`, `clock YYYY-MM-DDTHH:MM:SS` (local time), and `sleep test`.
The last command takes the offline path with an extra 12-second timer.
Reconnect after USB reappears. Check `wake=4`, progressing RTC time,
`backup=1`, `mesh=1` and `ble=1`. No command is needed to run on battery.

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

This build uses node ID 6. Override `PICOPOD_NODE_ID` when building another device. Protocol identity and advertised route bounds are persisted before startup.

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
recovery still require a device test. The watch shows the counters in Network > Details and
the headless node uses `state`. Both show successful writes/failures.

Build measurements, reviewed source versions and remaining device checks are in
[DEVICE_AUDIT.md](DEVICE_AUDIT.md).

## Control Wi-Fi from Android

Connect to this gateway over Bluetooth in [LoRa Chat 1.3](https://github.com/mistrjirka/LORA-CHAT/tree/main).
Open **Wi-Fi** and enter this node's Wi-Fi password once. If Wi-Fi is already on,
tap **Refresh** and **Verify and save control key**. Otherwise tap **Turn hotspot on**.
After the gateway confirms, use the same screen to switch power and see the client count.
See the [setup guide](https://github.com/mistrjirka/DTProtocol/blob/main/docs/MESH_IP.md).
