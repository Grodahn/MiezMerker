# RFID spike: raw UART diagnostics for a 134.2-kHz FDX-B reader (#202)

Step 1 of the real-reader integration (parents #3, #4, #108, #112). Goal: learn
the reader's actual serial framing from **received raw bytes** before any
protocol parser exists. Step 2 (a production UART RFID driver behind the
existing `RfidReader` port) is a separate follow-up.

> **Status: physical measurements UNVERIFIED.** Firmware and host tests exist;
> no divider voltage, waveform, baud rate, frame or chip read has been recorded
> with real hardware yet. Every field marked UNVERIFIED below must be filled
> from a real bench session, never from simulated bytes.

## Hardware facts and limits

| Item | Known | Status |
| --- | --- | --- |
| Reader module | 5–9 V FDX-B animal-chip reader, pins `+5–9V`, `GND`, `TXD`, `RXD`, `ANT1/ANT2` | Exact model/ID unknown |
| Supply for tests | 5 V | Current budget UNVERIFIED |
| Antenna | Already on `ANT1/ANT2` | Never connect the coil to the ESP32 board |
| Unloaded `TXD` vs `GND` | ≈ 5 V DC (multimeter) | Waveform/idle polarity UNVERIFIED |
| Interface type | Hypothesis: 5-V TTL UART, idle HIGH | Could be true ±RS-232 or inverted — verify first |
| Baud/format | Hypothesis 9600 8N1, maybe 8N2 | **Not** confirmed device properties |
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
   divider node–`GND`: expect ≈ 3.0 V idle. **UNVERIFIED (not yet measured).**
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

Record each session; mark it UNVERIFIED until done on real hardware.

| # | Test | Expected observation | Result |
| --- | --- | --- | --- |
| 0 | Divider node idle voltage (reader powered) | ≈ 3.0 V | UNVERIFIED |
| 1 | Idle, no chip, 60 s | Stats `level=1`, no frames, no errors (or a periodic heartbeat frame) | UNVERIFIED |
| 2 | Reader powered, no chip in field | Same as 1, or periodic "no tag" frames | UNVERIFIED |
| 3 | Same chip presented 10× | Repeated identical frames; note length, start/end bytes, checksum position, repeat interval | UNVERIFIED |
| 4 | Second chip | Frames differ only in ID (and checksum) bytes | UNVERIFIED |
| 5 | Baud/format sweep if 1–4 show framing errors or garbage | Clean frames with no `framing`/`parity` flags at exactly one setting | UNVERIFIED |

Results to fill in (mask chip IDs):

- Confirmed baud / data / parity / stop bits: **UNVERIFIED**
- Idle level and interface type (TTL / inverted / RS-232): **UNVERIFIED**
- Frame length, delimiters (e.g. STX/ETX, CR/LF), checksum: **UNVERIFIED**
- Chip-number representation (binary, ASCII hex, ASCII decimal, country code
  + national ID split, byte order): **UNVERIFIED**
- Repeat behavior while a chip stays in the field (interval, deduplication):
  **UNVERIFIED**
- Anonymized example telegram(s): **none recorded yet**

## Hand-over to step 2 (production driver)

Step 2 may start only after the table above is filled from real hardware. It
then implements a separate `RfidReader` adapter (no raw dumps, no development
flag), validates frames by the measured delimiter/checksum rules, maps the ID
to the canonical chip string already used by `Core::record_chip_read`, and
keeps capture, deduplication, storage, BLE/ACK and backend semantics unchanged.
