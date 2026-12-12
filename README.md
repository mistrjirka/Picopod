# Picopod

Picopod is a small LoRa mesh project with production firmware for the LilyGo
T-Watch S3, Heltec Wireless Stick Lite V3, and a custom RP2040 board.

## Build and flash from Arch Linux

The localhost browser UI selects the device type, node ID, upload port,
Build-only/Flash action, and optional debug echo mode. It streams bounded logs
and can cancel the active PlatformIO process:

```bash
sudo pacman -S --needed git python
python -m venv .venv
.venv/bin/pip install --upgrade platformio
./flash-ui.sh
```

See [FLASHING_UI.md](FLASHING_UI.md) for device-specific details. Production
firmware is maintained in the `espwatch`, `heltec-stick-lite-v3`, and
`refactor-to-radiolib` branches. The flasher fetches and builds those branches in
an isolated cache, so this checkout is not switched or modified.

## Mesh Wi-Fi and Bluetooth

The [Heltec](https://github.com/mistrjirka/Picopod/tree/heltec-stick-lite-v3) and
[watch](https://github.com/mistrjirka/Picopod/tree/espwatch) branches now target
433 MHz hardware. Check the radio variant before flashing. Connect through
**Scan for gateways** in LoRa Chat 1.3 and select **Wi-Fi**.
Follow the [first-time setup guide](https://github.com/mistrjirka/DTProtocol/blob/main/docs/MESH_IP.md).

Use distinct node numbers from 1 to 254. These ESP32 firmware builds use
compile-time IDs. The Heltec profiles `heltec-1` and `heltec-4` select nodes
1 and 4. The generic Heltec profile defaults to 12 and `twatch-s3` to 6.
Use the board branch and PlatformIO build flags to change these IDs.
The browser's node ID field alone does not override them in these builds.
