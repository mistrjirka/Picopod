# Device integration audit

Reviewed 2026-12-11. Board baseline: `a5b788e654e8b059ff5070df2855ca0377f8f3a4`.

Protocol submodule: [`a50ed8099d8825942b79caa8cf731a47dbf40d26`](https://github.com/mistrjirka/DTProtocol/tree/a50ed8099d8825942b79caa8cf731a47dbf40d26).

## Result

The custom RP2040/LLCC68 target compiles with durable protocol state and explicit
offline provisioning. No device was flashed.

| Measured build value | Result |
|---|---:|
| PlatformIO target | `picopod_rp2040` |
| Static RAM | 12,132 / 262,144 bytes (4.6%) |
| Program flash | 120,256 / 2,093,056 bytes (5.7%) |
| Command exit status | 0 |

The final board source was built against `bbae5674d6912568028554119ea4461eb7ec1bd4`.
The pinned follow-up changes only a Python test. Its production source tree was
verified identical. Runtime heap usage is additional to static RAM.

```sh
pio run -e picopod_rp2040
```

## Changes and reasons

- Save destination generation and advertised route bounds before publication.
  Restore the bounds on reboot. An unchanged state does not write.
- Verify flash by closing and reopening EEPROM after every save. The pinned
  Arduino-Pico implementation calls void flash functions and otherwise returns
  true from `commit()` without checking the programmed bytes.
- Keep the radio reset pin low until state loads and the boot update saves.
  Blank, legacy-only or corrupt storage enters offline provisioning. It never
  silently becomes a fresh protocol identity.
- Require the explicit `provision-state` serial command to create new history.
  The command exists only in offline mode. The full routing domain must be
  powered off first. See [README.md](README.md).
- Limit serial work to 64 bytes per loop and discard an overlong line through
  its newline. The tail can no longer be interpreted as a second command.
  Reject a node ID followed by non-whitespace in `send`.
- Expose storage writes/failures alongside existing diagnostics and reject
  out-of-range build-time node identities.

## Flash durability boundary

The adapter uses the existing 4 KiB EEPROM sector at `0x101ff000` for the
configured 2 MiB Pico flash. It changes no partition boundaries. Capacity is
816 destination bounds.

A changed commit erases the entire sector. It is not a two-copy journal.
Power failure can destroy the current record. The safe response is then an
offline radio and manual whole-domain recovery. Even an entirely erased sector
is rejected because it could be the result of an interrupted erase/write.

The implementation and flash placement were inspected in the pinned
[Arduino-Pico EEPROM source](https://github.com/earlephilhower/arduino-pico/blob/9a0bc35654e9af3eccfb88c54f9cc73f9e153ac6/libraries/EEPROM/src/EEPROM.cpp)
and the pinned
[PlatformIO flash-layout builder](https://github.com/maxgerhardt/platform-raspberrypi/blob/9c167c6b8aac4f4cfa6d55a0c4e5b848795150c0/builder/main.py).

Flash wear is not spread across multiple sectors. Measure the write count and
latency under real route changes before long unattended use. Physical power-cut
tests are still required.

## Radio profile

The historical custom-board settings remain: node 6, LLCC68, 433.425 MHz,
EU433 channel 2, SF8, BW125, CR4/7 and private sync word. Wiring remains MISO12,
MOSI11, SCK10, NSS13, DIO1 9, RST14 and BUSY19.

The watch and Heltec use 868.1 MHz and SF9. They cannot exchange frames with this
board's current profile. Changing the frequency requires checking the actual
radio module and antenna. This audit did not retune the custom hardware.

The board explicitly configures a 200,000 Hz SPI clock. The simulator reference
uses 2 MHz. The configured transfer rate is therefore ten times slower on this
board. Sending 100 bytes takes a nominal 4 ms versus 0.4 ms for the bits alone.
These are calculated values, not measurements, and exclude command overhead,
BUSY waits and flash pauses. The existing clock was retained because the
custom wiring has not been tested at a higher speed.

## Counter interpretation

The first storage counter counts successful adapter save calls, including a
boot save and any verified no-op save. The second is DTProtocol's count of
failed runtime save callbacks. Boot/provisioning failures are printed before
normal diagnostics exist. Neither counter is a physical sector-erase count.
The 816-entry limit concerns all retained destination bounds, including nodes
that are no longer reachable. It is not a limit on only the current route table.
