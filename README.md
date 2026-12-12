# Picopod Heltec Wireless Stick Lite V3

This firmware targets 433 MHz boards at 433.425 MHz, SF8,
BW125, CR4/7 and −5 dBm requested output. Check antenna, power and airtime
before deployment. The EU433 default is 30% at all power settings. Queued link ACKs are enabled.
Use the 10% override if required by the radiated power and local rules. The bench
uses a separate sync word, serial control and bounded transmissions. Its
[hardware results](https://github.com/mistrjirka/DTProtocol/tree/bench/433-hardware-20261211/bench)
do not certify this app or storage migration.

Headless Picopod node for the Heltec Wireless Stick Lite V3 (ESP32-S3 + SX1262).
It runs DTProtocol v4 and exposes the same BLE gateway as the watch.

## Wi-Fi hotspot and USB

Hold BOOT for 1.5 seconds after startup to toggle Wi-Fi. Alternatively use
`hotspot on`, `hotspot status` and `hotspot off` over the CP2102 serial
console at 115200 baud. With Wi-Fi on, send `hotspot key` to see the
password. Join `Picopod-4` and open `http://10.77.4.1/` for node 4.
Replace 4 with your node number. The page shows your client IP.

The Linux USB helper works independently of Wi-Fi. See the
[mesh IP guide](lib/DTProtocol/docs/MESH_IP.md) for setup and limits.
Use a trusted local mesh. Wi-Fi starts off after a reset.

## Hardware

The radio pins are explicit in `src/main.cpp`:

| Signal | GPIO |
|---|---:|
| NSS | 8 |
| SCK | 9 |
| MOSI | 10 |
| MISO | 11 |
| reset | 12 |
| BUSY | 13 |
| DIO1 | 14 |

A local PlatformIO board definition names the actual product while reusing the
compatible Heltec ESP32-S3 Arduino variant. Startup first tries the usual 1.8 V
DIO3 TCXO configuration, then the externally powered oscillator mode so board
revisions fail visibly rather than hanging forever.

## Radio profile

The Heltec node matches the T-Watch exactly:

```text
EU433 channel 2 (433.425 MHz), SF8, BW125, CR 4/7, private sync word
```

The default node ID is 12. The `heltec-1` and `heltec-4` profiles set IDs 1 and 4. Mesh IP requires IDs from 1 to 254. Override `PICOPOD_NODE_ID` when building another device. Protocol identity and advertised route bounds are persisted in ESP32 Preferences.

Every node in one mesh needs a distinct ID in `1..65535`. Set
`-DPICOPOD_NODE_ID=<id>` in the PlatformIO build flags for additional devices.

## Build

```bash
pio run -e heltec_wireless_stick_lite_v3
```

The serial console at 115200 baud reports routes, radio status, BLE MTU and queue
drop counters. Fatal startup errors are logged and followed by a controlled
restart instead of an infinite silent loop.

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

## Control Wi-Fi from Android

Connect to this gateway over Bluetooth in [LoRa Chat 1.3](https://github.com/mistrjirka/LORA-CHAT/tree/main).
Open **Wi-Fi** and enter this node's Wi-Fi password once. If Wi-Fi is already on,
tap **Refresh** and **Verify and save control key**. Otherwise tap **Turn hotspot on**.
After the gateway confirms, use the same screen to switch power and see the client count.
See the [setup guide](https://github.com/mistrjirka/DTProtocol/blob/main/docs/MESH_IP.md).
