# Picopod custom RP2040 node

This review branch targets the owner's 433 MHz boards at 433.425 MHz, SF8,
BW125, CR4/7 and −5 dBm requested output. Check antenna, power and airtime
before deployment. The EU433 default is 30% at all power settings. Queued link ACKs are enabled.
Use the 10% override if required by the radiated power and local rules. The bench
uses a separate sync word, serial control and bounded transmissions. Its
[hardware results](https://github.com/mistrjirka/DTProtocol/tree/bench/433-hardware-20261211/bench)
do not certify this app or storage migration.

This target restores the third Picopod hardware variant. Repository history
shows that it is a **Raspberry Pi Pico / RP2040**, not an ESP8266 or ESP32. The
Pico module sits on the custom Picopod PCB with an LLCC68/SX126x-compatible LoRa
radio.

## Recovered board wiring

| Function | RP2040 GPIO |
|---|---:|
| SPI1 MISO | 12 |
| SPI1 MOSI | 11 |
| SPI1 SCK | 10 |
| Radio CS/NSS | 13 |
| Radio DIO1 | 9 |
| Radio reset | 14 |
| Radio BUSY | 19 |
| Status LED | 25 |

The latest historical target used EU433 channel 2 (`433.425 MHz`), SF8,
125 kHz bandwidth and coding rate 4/7. These match the 433 MHz watch and Heltec profiles.

Every node in one mesh needs a distinct ID in `1..65535`. Set
`-DPICOPOD_NODE_ID=<id>` in the PlatformIO build flags for additional devices.

## Build

```bash
pio run -e picopod_rp2040
```

The PlatformIO environment pins the RP2040 platform fork at
`9c167c6b8aac4f4cfa6d55a0c4e5b848795150c0`, which resolves Arduino-Pico 6.0.0
at `9a0bc35654e9af3eccfb88c54f9cc73f9e153ac6`. RadioLib stays at the
DTProtocol-tested 6.6.0 release, and the exact DTProtocol v4 revision is a Git
submodule.

## Serial console

At 115200 baud:

```text
status
routes
send <node> <text>
reboot
help
```

The firmware persists DTPK identity and advertised route bounds in emulated EEPROM,
retries radio initialization and exposes radio/heap diagnostics. Invalid
routing state keeps the radio in reset and enters serial provisioning mode.

## Durable protocol state

The firmware stores the local destination generation and the minimum route
metrics this node has advertised. It restores these safety bounds before
processing mesh traffic. Live routes are rediscovered after boot.

A boot increments and saves the restored generation. Runtime generation or
advertised-bound changes are saved before publication. Unchanged snapshots do
not write. Invalid checksums, blank storage, or failed boot writes stop startup.
A runtime write failure prevents the corresponding protocol state from being
published and is counted in diagnostics.

The blob limit is 4096 bytes: a 14-byte header/checksum plus five bytes per
destination permits 816 remembered destination bounds. The state intentionally
retains bounds for destinations that disappear. Exceeding capacity rejects the
write rather than discarding loop-prevention history.

### Provisioning and recovery

A blank sector can mean either a new board or power loss during a previous
flash erase. The firmware does not guess. Blank, legacy-only or corrupt state
keeps the transceiver in reset before any radio initialization.

1. Power off every node in the routing domain. This discards live routes that
   depended on the missing history.
2. Flash the updated firmware on all participating nodes.
3. Connect this board to its 115200-baud serial console. Keep other nodes off.
4. Send `provision-state` followed by a newline.
5. Wait for `Routing state verified. Rebooting.`. Start the remaining nodes only
   after all nodes that need provisioning have completed it.

The command writes a fresh empty routing history, verifies flash readback and
reboots. A valid legacy boot counter is retained, then incremented by normal
boot. The command exists only in offline provisioning mode. It is unavailable
during normal mesh operation. A failed write leaves the radio offline.

Erasing saved state or restoring an older backup requires the same whole-mesh
reset procedure. Normal reboots restore the full checksummed state without
operator action. A power cut during a single-sector update can require manual
recovery. This storage adapter is fail-closed, not an atomic two-copy journal.

The diagnostic storage counters show successful save calls / failed runtime
protocol save attempts since boot. Successful calls include boot saves and can
include a no-op save that did not erase flash. The failure counter excludes
boot/provisioning errors, which are printed before normal diagnostics start.
These counters do not measure physical erase cycles or message delivery.

RP2040 uses its reserved 4 KiB EEPROM sector. Each changed committed state
erases that sector. This adapter has no wear leveling. Flash endurance and
power-cut recovery have not been measured on the board. Measure the write
counter under real movement before long unattended use. A torn, blank or corrupt
record blocks startup and requires the provisioning procedure above.

Serial commands are bounded to 255 bytes. An overlong line is discarded through
its newline. Processing at most 64 input bytes per loop keeps DTP service
running during a continuous serial stream.

Build measurements, reviewed source versions and remaining device checks are in
[DEVICE_AUDIT.md](DEVICE_AUDIT.md).
