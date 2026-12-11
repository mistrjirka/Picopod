# Device integration audit

Reviewed 2026-12-11. Board baseline: `e588b934613716780f82f4de96f6f0b789d9fd6f`.

Protocol submodule: [`a50ed8099d8825942b79caa8cf731a47dbf40d26`](https://github.com/mistrjirka/DTProtocol/tree/a50ed8099d8825942b79caa8cf731a47dbf40d26).

## Result

The supported T-Watch S3 target compiles with the durable-state DTProtocol
integration and the local library update. No device was flashed. The build does
not establish radio range, battery life, power-cut recovery or touch accuracy.

| Measured build value | Result |
|---|---:|
| PlatformIO target | `twatch-s3` |
| Static RAM | 49,780 / 327,680 bytes (15.2%) |
| Program flash | 1,421,981 / 6,553,600 bytes (21.7%) |
| Command exit status | 0 |

Static RAM excludes runtime heap allocations, BLE buffers and LVGL PSRAM use.
The final board source was built against `bbae5674d6912568028554119ea4461eb7ec1bd4`.
The pinned follow-up changes only a Python test. Its production source tree was
verified identical to that compiled revision.

```sh
pio run -e twatch-s3
```

## Changes and reasons

- Save destination generation and advertised route bounds before the protocol
  publishes them. Restore the bounds before receiving mesh traffic. This
  prevents reboot from silently forgetting the loop-prevention history.
- Remove random identity fallback on a failed NVS open. A random generation
  does not guarantee freshness. Invalid state and failed boot writes stop
  protocol startup.
- Keep send completion in a dedicated one-element queue. Incoming-message
  bursts can no longer discard completion and leave the Send button disabled.
- Retry failed UI-settings writes. A failed storage call no longer clears the
  pending-save flag.
- Allow a build-time `PICOPOD_NODE_ID` override and reject zero/out-of-range IDs.
  Reserve zero for an empty UI selection so valid node 65535 remains selectable.
- Review and selectively incorporate official T-Watch S3 fixes. Exact upstream
  revision, local changes and the dependency boundary are in
  [UPSTREAM.md](lib/LilyGoWatchLocal/UPSTREAM.md).

The firmware still runs UI handling on its main loop. BLE and protocol callbacks
enqueue UI events. They do not call LVGL from another task.

## Integration profile

| Setting | T-Watch S3 |
|---|---|
| Default node ID | 3 |
| Radio | SX1262, inherited by the local watch adapter |
| Frequency | 868.1 MHz, EU868 channel 0 |
| Modulation | SF9, BW125, CR4/7, private sync word |
| Mobility hint | Enabled |
| Persistent storage | ESP32 NVS, `dtpk/routing-state` |

The Heltec default profile matches. The custom RP2040 board uses 433.425 MHz and
SF8. It is a different radio profile and will not join this mesh as configured.

## Remaining device checks

1. Perform the whole-mesh upgrade procedure in [README.md](README.md) before
   replacing firmware that stored only a boot counter.
2. Interrupt power while saving protocol state. Confirm recovery retains a
   valid history or blocks startup. The host checks do not model NVS flash.
3. Observe the `NVS` successful-write/failure counters during movement and
   repeated route changes. Storage latency and endurance were not measured.
4. Send from the watch while receiving a burst, disconnect BLE, and let the
   display sleep. Confirm Send becomes usable again after the result.
5. Check touch edges, two repeated display-off requests, wake, charging and
   vibration on the actual watch.

Compatibility branches for newer IDF/SensorLib are retained from upstream.
Only the pinned Arduino-ESP32 2.0.9 and SensorLib 0.1.8 dependency set was built.

## Counter interpretation

The first storage counter counts successful adapter save calls, including a
boot save and any verified no-op save. The second is DTProtocol's count of
failed runtime save callbacks. Boot/provisioning failures are printed before
normal diagnostics exist. Neither counter is a physical sector-erase count.
The 816-entry limit concerns all retained destination bounds, including nodes
that are no longer reachable. It is not a limit on only the current route table.
