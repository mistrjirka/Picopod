# Device integration audit

Reviewed 2026-12-11. Board baseline: `b82bc94fcac9e7ad5f90453418eddf645823a8d3`.

Protocol submodule: [`a50ed8099d8825942b79caa8cf731a47dbf40d26`](https://github.com/mistrjirka/DTProtocol/tree/a50ed8099d8825942b79caa8cf731a47dbf40d26).

## Result

The Heltec Wireless Stick Lite V3 target compiles with the durable-state DTP
integration. No device was flashed.

| Measured build value | Result |
|---|---:|
| PlatformIO target | `heltec_wireless_stick_lite_v3` |
| Static RAM | 46,584 / 327,680 bytes (14.2%) |
| Program flash | 990,749 / 3,342,336 bytes (29.6%) |
| Command exit status | 0 |

Static RAM excludes runtime heap and BLE allocations. The final board source was built against
`bbae5674d6912568028554119ea4461eb7ec1bd4`. The pinned follow-up changes only a
Python test. Its production source tree was verified identical. Rebuild with:

```sh
pio run -e heltec_wireless_stick_lite_v3
```

## Changes and reasons

- Persist destination generation and advertised route bounds before publishing
  them. Restore loop-prevention history before processing protocol traffic.
- Stop protocol startup on invalid state or a failed boot save. Remove the old
  random fallback, which could reuse an older generation.
- Expose successful state writes and rejected writes as `state=success/failure`
  in the existing diagnostics.
- Make node identity configurable with `PICOPOD_NODE_ID` and reject invalid IDs.
- Correct the README default node identity from 2 to the code's actual value 12.
  Correct old v3 boot and documentation labels to the current wire version v4.

## Integration profile

The default is node 12 on 868.1 MHz, EU868 channel 0, SF9, BW125, CR4/7 and the
private sync word. It matches the watch. The RP2040 custom board's 433.425 MHz,
SF8 profile does not match.

Radio wiring remains SCK9, MISO11, MOSI10, NSS8, RST12, DIO1 14 and BUSY13.
RadioLib controls the board's RF switch through DIO2 and the TCXO through DIO3.
The existing startup retries and explicit radio errors remain in place.

## Device validation still required

Follow the whole-mesh migration procedure in [README.md](README.md). Then test
watch-to-Heltec delivery, a node reboot while relaying, BLE disconnect/reconnect
and power interruption during a state update. Record the `state` counters
under actual movement. Cross compilation checks API and linker compatibility.
It does not measure NVS durability, flash latency, radio behavior or endurance.

## Counter interpretation

The first storage counter counts successful adapter save calls, including a
boot save and any verified no-op save. The second is DTProtocol's count of
failed runtime save callbacks. Boot/provisioning failures are printed before
normal diagnostics exist. Neither counter is a physical sector-erase count.
The 816-entry limit concerns all retained destination bounds, including nodes
that are no longer reachable. It is not a limit on only the current route table.
