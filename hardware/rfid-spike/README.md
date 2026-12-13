# RFID spike: raw UART diagnostics for a 134.2-kHz FDX-B reader (#202)

Step 1 of the real-reader integration (parents #3, #4, #108, #112). Goal: learn
the reader's actual serial framing from **received raw bytes** before any
protocol parser exists. Step 2 (a production UART RFID driver behind the
existing `RfidReader` port) is a separate follow-up.

> **Status (bench session 2026-12-05):** divider level, UART format, frame
> layout, checksum and repeat behavior are **confirmed with real hardware** and
> one real chip (decoded number matched the chip's printed number). Still
> UNVERIFIED: oscilloscope waveform, supply current budget, a second chip and
> holds longer than ~16 s. Never mark anything confirmed from simulated bytes.

## Hardware facts and limits

| Item | Known | Status |
| --- | --- | --- |
| Reader module | 5–9 V FDX-B animal-chip reader, pins `+5–9V`, `GND`, `TXD`, `RXD`, `ANT1/ANT2` | Exact model/ID unknown |
| Supply for tests | 5 V | Reads stable; current budget UNVERIFIED |
| Antenna | Already on `ANT1/ANT2` | Never connect the coil to the ESP32 board |
| Unloaded `TXD` vs `GND` | ≈ 5 V DC (multimeter) | Idle HIGH confirmed; no scope capture (UNVERIFIED) |
| Interface type | 5-V TTL UART, non-inverted, idle HIGH | **Confirmed** by error-free decoding (no scope) |
| Baud/format | 9600 Bd, 8 data bits, no parity, ≥ 1 stop bit | **Confirmed** (1 vs 2 stop bits indistinguishable for an 8N1 receiver) |
| Reader `RXD` | Left **unconnected** | Never send unknown commands |

ISO 11784/11785 defines the air interface and the 64-bit FDX-B ID, **not** the
UART frame of this module. Do not assume a standard UART telegram.

## Wiring (receive only)

```text
Reader TXD ──[ 6.6 kΩ ]──┬──── ESP32-C3 SuperMini GPIO4 (UART1 RX)
                         │
                      [ 9.8 kΩ ]
                         │
Reader GND ──────────────┴──── ESP32-C3 GND   (common ground is mandatory)
Reader +5–9V ── separate stable 5-V supply (or a 5-V rail with enough current)
Reader RXD   ── not connected
ANT1/ANT2    ── antenna coil only
```

Expected divider output: 5 V × 9.8 / (6.6 + 9.8) ≈ **2.99 V HIGH** (below the
C3's 3.3-V rail, above its V_IH). Source impedance ≈ 3.9 kΩ, fine at 9600 Bd.
The firmware enables the internal pull-up (~45 kΩ) on GPIO4; with the divider
connected it shifts the HIGH level by only a few tens of mV.

Before connecting the divider node to GPIO4:

1. Power the reader from 5 V, measure `TXD`–`GND` again, then measure the
   divider node–`GND`: expect ≈ 3.0 V idle. **Measured 2.99 V at GPIO4 idle
   (2026-12-05, reader powered, divider connected).** No data arrived until a
   solder fault was fixed: if all stats counters stay 0, check joints first.
2. If available, check the node with an oscilloscope/logic analyzer: idle HIGH,
   start bits LOW, swing 0 V…≈3 V, no negative voltage. A negative or inverted
   idle level means RS-232: **stop** and use a proper level converter instead.
3. Confirm a common ground and that the 5-V supply does not sag while reading.
4. Never connect a 5-V signal directly to any ESP32-C3 GPIO.

### Pin choice

`CONFIG_MM_DEV_UART_DIAG_RX_PIN` defaults to **GPIO4** (header pad `4`).
GPIO3 stays reserved for the optional #112 development button, GPIO2/8/9 are
strapping/BOOT pins, GPIO18/19 native USB, GPIO12–17 flash. GPIO4 is also the
JTAG `MTMS` pad; this board uses the built-in USB-Serial-JTAG, so external JTAG
on GPIO4–7 is unused. Configure and compile time reject strapping pins and
any collision with `CONFIG_MM_DEV_GPIO_RFID_PIN`, so the button mock can stay
enabled unchanged. UART0 (GPIO20/21) is not used; the console is USB.

## Firmware behavior

- Only in an explicit development build: `MM_DEVELOPMENT_BUILD=ON` **and**
  `CONFIG_MM_DEV_UART_DIAG=y` (profile `sdkconfig.uart-diag` layered on
  `sdkconfig.dev`). Release/production configure fails with this flag, and the
  code is not compiled there. There is no runtime switch in production.
- UART1, receive-only (no TX pin, no TX buffer), 1024-byte driver ring buffer,
  RX timeout ≈ 3 characters, configurable baud, parity (N/E/O) and stop bits
  (1/2); 8 data bits.
- A separate low-priority task blocks on the driver event queue. It never takes
  the board state mutex and has no path into `Core`, `record_chip_read`,
  storage, claiming, time trust, BLE/ACK or HTTP.
- Frames end after `CONFIG_MM_DEV_UART_DIAG_FRAME_GAP_MS` (default 20 ms)
  without bytes. Bursts over 64 bytes are split (`flags=split`) without loss.
  FIFO/ring overflow (input flushed), framing, parity and break events are
  counted and attached to the affected frame; errors without bytes produce an
  empty `len=0` frame.
- At most `CONFIG_MM_DEV_UART_DIAG_MAX_FRAMES_PER_SEC` (default 5) frames per
  second are dumped; further frames are counted as `suppressed`.
- Every 10 s a stats line reports pin, format, the current RX pin level and
  counters. Idle TTL UART reads `level=1`; a persistent `level=0` or growing
  `breaks` hints at an inverted/RS-232 line or a missing pull-up path.

Log format (USB console, tag `uart-diag`):

```text
W uart-diag: DEVELOPMENT raw UART diagnostics: UART1 RX=GPIO4 9600 8N1 gap=20ms max=5/s; ...
I uart-diag: frame=3 t_ms=12345.678 gap_ms=250.123 len=16 flags=none hex=02 30 31 ... ascii=.01...
I uart-diag: stats rx=GPIO4 9600 8N1 level=1 bytes=48 frames=3 framing_errors=0 parity_errors=0 overflows=0 breaks=0 splits=0 suppressed=0
```

`t_ms`/`gap_ms` are driver-event arrival times (≈ RX timeout resolution), not
per-byte timestamps.

## Privacy

Raw frames can contain **real animal chip numbers** (and thus owner-linked
data). Logs exist only on the local, trusted USB monitor. Keep capture files
private and out of Git; when sharing, mask the ID digits (e.g. keep header,
length and checksum bytes, replace ID bytes with `XX`). No continuous dumps:
capture only the sessions below.

## Build, flash, monitor (Windows / ESP-IDF 6.1)

Use a separate build directory and SDKCONFIG; never reuse a production cache.

```powershell
Push-Location firmware-esp32/idf
& ../tools/idf.ps1 -Ccache -IdfArguments @('-B','build-uart-diag','-D',
  'SDKCONFIG=sdkconfig.local-uart-diag','-D',
  'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.dev;sdkconfig.uart-diag',
  '-D','MM_DEVELOPMENT_BUILD=ON','build')
Pop-Location
```

Find the board's port (Espressif native USB VID `303A`) instead of assuming a
fixed COM number, read the chip MAC, then flash with the data-preserving tool.
It writes only bootloader, partition table and application; it never erases
NVS, reprovisions or factory-resets:

```powershell
python firmware-esp32/tools/serial_capture.py   # without --port: lists Espressif USB ports only
python -m esptool --chip esp32c3 --port <PORT> chip-id
python firmware-esp32/tools/flash_board.py --port <PORT> --expected-mac <MAC> --build-dir firmware-esp32/idf/build-uart-diag
```

Capture a bounded session (1–60 s per run) to a private file outside Git (no
reset, no commands):

```powershell
python firmware-esp32/tools/serial_capture.py --port <PORT> --seconds 60 --output $env:LOCALAPPDATA\MiezMerker\uart-diag-idle.txt
```

`idf.py -p <PORT> monitor` also works but resets the board on connect (normal
reboot, no data loss; Ctrl+] exits). The native USB port re-enumerates after
reset; if the port disappears, wait and re-select it. If flashing fails, hold
BOOT while tapping RESET to enter the ROM download mode. If a capture/monitor
reset leaves the board in the ROM loader (`waiting for download`, observed once
with `serial_capture.py --reset` on 2026-12-05), boot the application with
`python -m esptool --chip esp32c3 --port <PORT> --before no-reset --after watchdog-reset chip-id`
(no flash write) and capture again without `--reset`. Note that the
firmware arms a factory reset only after BOOT is held ≥ 12 s **twice**; a
short BOOT press never resets identity. Do not use `erase-flash`.

To try another hypothesis (e.g. 8N2, 19200 Bd), change only the
`CONFIG_MM_DEV_UART_DIAG_*` lines in `sdkconfig.local-uart-diag` (or via
`idf.py -B build-uart-diag menuconfig`), rebuild incrementally and reflash.

## Bench test procedure and results

Bench session 2026-12-05: ESP32-C3 SuperMini, firmware `f368fc0` (`uart-diag`
profile, 9600 8N1, gap 20 ms), reader on 5 V, one real FDX-B animal chip.

| # | Test | Expected observation | Result |
| --- | --- | --- | --- |
| 0 | Divider node idle voltage (reader powered) | ≈ 3.0 V | **2.99 V** ✓ |
| 1 | Idle, no chip, several minutes | No frames, no errors | **No output**, `level=1`, 0 errors ✓ (no heartbeat) |
| 2 | Reader powered, no chip in field | Same as 1 | Same as 1 ✓ (no "no tag" frames) |
| 3a | Same chip passed through the field repeatedly | Identical frames, repeat interval | **13 byte-identical frames**, 0 framing/parity/overflow errors; min gap **1235.7 ms**, typical 1.24–1.59 s ✓ |
| 3b | Chip moved in until the read LED lit, then held still (~16 s), then removed | Repeats while held? | **Exactly 1 frame**; none while held, none on removal ✓ |
| 4 | Second chip | Frames differ only in ID (and checksum) bytes | UNVERIFIED (no second chip yet) |
| 5 | Baud/format sweep | Only needed on errors | Not needed: 9600 8N1 error-free ✓ |

Confirmed results:

- **Line:** 5-V TTL UART, idle HIGH, 9600 Bd 8N1 (≥ 1 stop bit), divider
  output 2.99 V. Unsolicited output only; reader `RXD` stayed unconnected.
- **Frame:** fixed **30 bytes**, `0x02` (STX) … `0x03` (ETX), printable ASCII
  payload, no CR/LF. Layout (byte offsets):

  | Bytes | Content | Encoding |
  | --- | --- | --- |
  | 0 | `0x02` STX | binary |
  | 1–10 | National ID (38 bit) | 10 ASCII hex digits, **least significant digit first** |
  | 11–14 | Country / manufacturer code (10 bit) | 4 ASCII hex digits, least significant digit first |
  | 15 | Data-block flag | ASCII `0`/`1` (observed `0`) |
  | 16 | Animal-application flag | ASCII `0`/`1` (observed `1`) |
  | 17–26 | Reserved / extended data | ASCII hex (observed all `0`) |
  | 27 | Checksum: XOR of bytes 1–26 (ASCII values) | binary |
  | 28 | Bitwise inverse of byte 27 | binary |
  | 29 | `0x03` ETX | binary |

- **Decoding check:** reversing the digit order of bytes 1–10 and 11–14 and
  converting hex → decimal produced exactly the 15-digit number printed for the
  test chip (country 968, national ID zero-padded to 12 digits). Read in the
  other direction, both fields would exceed their FDX-B bit widths.
- **Repeat behavior:** one frame per presentation of a chip; nothing while it
  stays in the field or when it leaves; reads at least ~1.2 s apart (passes
  faster than that do not light the read LED and produce no frame).
- **Anonymized example** (ID and checksum bytes masked; country 968):

  ```text
  02 XX XX XX XX XX XX XX XX XX XX 38 43 33 30 30 31 30 30 30 30 30 30 30 30 30 30 XX XX 03
  ```

Still UNVERIFIED: second chip, holds longer than ~16 s (a timed re-report),
oscilloscope waveform, supply current, behavior at 9 V supply.

## Hand-over to step 2 (production driver)

> Implemented in #203: production driver `firmware-esp32/src/rfid_uart_reader.cpp`
> and module card [`MM-RFID-0001`](../rfid-modules/MM-RFID-0001/README.md). The
> production reader and these diagnostics both use UART1 and are mutually
> exclusive (`sdkconfig.uart-diag` disables the production reader).

The measured format above is sufficient to start step 2. It implements a
separate `RfidReader` adapter (no raw dumps, no development flag) that:

- resynchronizes on `0x02`, accepts only complete 30-byte frames ending in
  `0x03`, and rejects frames whose XOR checksum (byte 27) or inverse (byte 28)
  does not match, or whose ID/country digits are not ASCII hex;
- decodes both fields with reversed digit order and checks the FDX-B ranges
  (national ID ≤ 2^38 − 1, country ≤ 1023) before forming the 15-digit decimal
  number; the exact canonical chip string must be aligned with the one already
  used by `Core::record_chip_read`;
- treats a frame as one presentation event. The reader already suppresses
  repeats while a chip stays in the field, so the existing 2000-ms Core
  deduplication rarely triggers and visit duration is not observable with this
  reader. Whether that is acceptable is a step-2 design decision;
- keeps capture, storage, BLE/ACK and backend semantics unchanged and never
  logs full chip numbers outside development diagnostics.

Before closing step 2, repeat test 4 (second chip) and a long hold (≥ 60 s).
