# T-Watch S3 upstream review

Reviewed 2026-12-11 against [Xinyuan-LilyGO/TTGO_TWatch_Library, `t-watch-s3`](https://github.com/Xinyuan-LilyGO/TTGO_TWatch_Library/tree/9884d62113cd2f7aa77cd179c346b9017eb08301), commit `9884d62113cd2f7aa77cd179c346b9017eb08301`.

`LilyGoWatchLocal` is a maintained Picopod adaptation. The official S3 branch and the `master` branch target different library architectures. Updating this project means reviewing S3 changes and keeping the integration required by DTProtocol.

## Changes incorporated in `2.0.0-picopod.2`

| Change | Result |
|---|---|
| Upstream brightness condition checks both previous brightness and requested nonzero level | Calling `setBrightness(0)` twice leaves the display power off. |
| Upstream ESP-IDF 5 LEDC guards | Old Arduino-ESP32 uses PWM channel APIs. New cores use pin APIs. Attachment failure returns an initialization error. |
| Upstream SensorLib API guards | Supports the renamed `begin`, `setRemapAxes`, clock-output and vibration-mode APIs while retaining the pinned SensorLib 0.1.8 branch. |
| Upstream PMU interrupt initialization order | Clear pending interrupt flags after configuring enabled sources. Apply methods to this instance. |
| Local SX1262 startup error propagation | A failed radio initialization causes a visible startup failure instead of continuing with an unusable radio. |
| Local rotated-touch coordinate correction | A zero edge coordinate maps to 239 on a 240-pixel display, instead of the off-screen coordinate 240. |

## Picopod changes retained

- SX1262 inheritance and its SPI instance remain compatible with `SX1262 &radio = watch` and DTProtocol's MAC interface.
- Filesystem mounting and automatic FFat formatting remain absent. The UI has no filesystem assets.
- LVGL runs in the Arduino loop. There is no second task calling its timer handler.
- LVGL 8 receives a pixel count for its draw buffers. PSRAM allocation uses bytes and checks both allocations.
- Brightness increment/decrement helpers remain immediate. Blocking fade loops would delay radio service.
- USB input remains capped at the existing 500 mA setting. Upstream's changed 900 mA setting is not imported.
- Unused GPS/audio power domains and dependencies remain disabled.
- Initialization retains explicit member values and the shorter nonblocking application startup structure.

## Build boundary

The supported build still pins Arduino-ESP32 through `espressif32@6.3.0`, RadioLib 6.6.0, TFT_eSPI 2.5.43, LVGL 8.4.0, XPowersLib 0.2.4 and SensorLib 0.1.8. The compatibility branches do not mean every newer dependency combination has been built or tested. The actual board-build result is recorded in the root audit notes.
