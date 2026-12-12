# Device integration audit

Reviewed 2026-12-11. Board baseline: `e588b934613716780f82f4de96f6f0b789d9fd6f`.

Protocol submodule: [`be0a4fd`](https://github.com/mistrjirka/DTProtocol/tree/be0a4fd652059445e5a5ff5cf8347287dc403e45).

## Original audit result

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
| Frequency | 433.425 MHz, EU433 channel 2 |
| Modulation | SF8, BW125, CR4/7, private sync word |
| Mobility hint | Enabled |
| Persistent storage | ESP32 NVS, `dtpk/routing-state` |

The 433 MHz Heltec and custom RP2040 profiles match this watch.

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

## Watch power and UI follow-up, 2026-12-12

The installed night image matched the raw radio bench revision 17. The UI
build pins DTProtocol `ec43fd7`. Only the application partition was written.
The release used 49,956 bytes of static RAM and 1,484,729 bytes of program
space. Release application binary SHA-256:

`e40b571183e75f3e68ca71a888070f97091577de99ca718a69ff3cbb06215677`

The RTC originally returned a plausible date in February 2025 without a
voltage flag. A USB time correction was read back successfully. The charger
enable and configured target were read back from AXP2101. Test the PCF8563
low-voltage flag separately from the wall clock value.

The initial offline wake attempt exposed a startup stall while scanning
the unpowered touch bus. Power rails now come up before touch bus init.
The optional address scan is off in normal builds. Test builds with
`-DPICOPOD_UI_TEST` can select `page 0` through `page 6` and capture the
240 x 240 RGB565 buffer with `frame` over USB. These controls are absent
from the release. Display capture checks layout, not physical touch.

For the standby check, record two `status` lines several seconds apart
between `screen off` and `screen on`, then another once rendering resumes.
For each timed wake, log `status`, issue `sleep test`, check USB disappears,
then reconnect after 16 seconds and query `status` again. Repeat three times.
Do this on an isolated test node with no pending messages. USB power
remains connected. A wake reason of 4 is the ESP timer.

Run from the root:

```sh
g++ -std=c++11 -Wall -Wextra -Werror tests/clock_data.cpp -o /tmp/picoclock && /tmp/picoclock
python3 tests/check_power_log.py tests/power_trace.txt
```

These checks do not measure main or backup current, verify a physical
key press, prove retention with the main battery disconnected, or test
an end-to-end message to another production node.
