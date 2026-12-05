# MM-RFID-0001 — 134.2-kHz FDX-B UART reader (first measured type)

| Field | Value |
| --- | --- |
| Type ID | `MM-RFID-0001` (stable; first measured module, #202/#203) |
| Firmware decoder profile | `fdxb-ascii-hex-30` (`DecoderProfile::fdxb_ascii_hex_30`) |
| Firmware selection | `CONFIG_MM_RFID_MODULE_ID="MM-RFID-0001"` |
| Card status | Protocol **confirmed** with real hardware and one real chip; see open evidence below |

Measurement details and raw-diagnostics procedure: [`../../rfid-spike/README.md`](../../rfid-spike/README.md)
(#202, bench session 2026-12-05). This card summarizes and links; it does not
replace those notes.

## Photos and identification

| Evidence | Status |
| --- | --- |
| `front.jpg` (component side, markings, antenna pads) | **OPEN** — no real photo in the repository yet |
| `back.jpg` (solder side, PCB revision) | **OPEN** — no real photo in the repository yet |
| Manufacturer / model | **Unknown** (no datasheet; not invented) |
| Visible chip/PCB markings | **OPEN** — to be transcribed from the photos |
| Supplier | Unknown |

When adding photos: sharp, real images only, no chip tag with a readable real
number in frame. Until both photos exist, a visually similar module must not
be assumed to be `MM-RFID-0001` without repeating the electrical and protocol checks.

## Pinout and electrical

| Item | Value | Status |
| --- | --- | --- |
| Pins | `+5–9V`, `GND`, `TXD`, `RXD`, `ANT1`, `ANT2` (board labels) | Confirmed |
| Supply range | 5–9 V (board label) | Label only |
| Tested supply | 5 V | Confirmed, reads stable |
| 9-V operation | — | **UNVERIFIED** |
| Supply current | — | **UNVERIFIED** (not measured) |
| `TXD` logic | 5-V TTL UART, non-inverted, idle HIGH (≈ 5 V unloaded) | Confirmed (multimeter + error-free decoding; no scope) |
| Oscilloscope waveform | — | **UNVERIFIED** |
| `RXD` | Left unconnected; no command needed (unsolicited output) | Confirmed |
| Antenna | Coil on `ANT1/ANT2` only; never connect it to the ESP32 | Confirmed |
| Air interface | ISO 11784/11785 FDX-B | Confirmed with one chip |
| HDX | — | **UNVERIFIED** / not required |

## Tested reference circuit (node board, not a module property)

```text
Module TXD ──[ 6.6 kΩ ]──┬──── ESP32-C3 SuperMini GPIO4 (UART1 RX, CONFIG_MM_RFID_UART_RX_PIN)
                         │
                      [ 9.8 kΩ ]
                         │
Module GND ──────────────┴──── ESP32-C3 GND   (common ground is mandatory)
Module +5–9V ── stable 5-V supply
Module RXD   ── not connected
```

Divider node idle **2.99 V** measured (5 V × 9.8 / 16.4). The firmware enables
the internal pull-up on the RX GPIO. **Never connect the 5-V TXD directly to a
GPIO.** GPIO4 is our board choice; another node may use a different free GPIO
(`CONFIG_MM_RFID_UART_RX_PIN`), but the divider/level adaptation is always required.

## UART and frame format (decoder `fdxb-ascii-hex-30`)

- 9600 Bd, 8 data bits, no parity, ≥ 1 stop bit (8N1 receiver; 1 vs 2 stop
  bits indistinguishable). Unsolicited, no CR/LF, no idle/no-tag frames.
- Fixed 30-byte frame:

| Bytes | Content | Encoding / firmware validation |
| --- | --- | --- |
| 0 | STX `0x02` | must match |
| 1–10 | National ID (38 bit) | 10 uppercase ASCII hex digits, **least significant first**; ≤ 2^38 − 1 |
| 11–14 | Country / manufacturer code | 4 uppercase ASCII hex digits, least significant first; ≤ 999 |
| 15 | Data-block flag | ASCII `0`/`1` |
| 16 | Animal-application flag | ASCII `0`/`1` |
| 17–26 | Reserved / extended data | uppercase ASCII hex (observed all `0`), not used |
| 27 | XOR of bytes 1–26 | must match |
| 28 | Bitwise complement of byte 27 | must match |
| 29 | ETX `0x03` | must match |

- **Canonical chip ID** handed to `Core::poll_reader`: 15 decimal digits =
  country zero-padded to 3 + national ID zero-padded to 12 (ISO 11784 decimal
  form, e.g. synthetic `999000012345678`). Country values 1000–1023 fit the
  10-bit FDX-B field but have no 15-digit form and are rejected.
- Anything else (wrong framing, checksum, complement, character, range,
  truncated frame, noise, UART framing/parity/break/overflow) produces **no**
  read; the framer resynchronizes on the next STX.

Anonymized frame (ID and checksum bytes masked, country 968):

```text
02 XX XX XX XX XX XX XX XX XX XX 38 43 33 30 30 31 30 30 30 30 30 30 30 30 30 30 XX XX 03
```

## Repeat behavior and its consequence

The module emits **exactly one frame per chip presentation**: nothing while the
chip stays in the field (held ~16 s) and nothing on removal; re-presentations
are ≥ ~1.2 s apart. Therefore:

- The Core's 2000-ms technical debounce rarely triggers with this module.
- **Visit duration / presence is not observable** with this module; a long
  stay yields one observation. The firmware does not synthesize extra events
  to compensate (decision deferred to visit-model work, #3/#4/#13).
- Whether the module re-reports after holds ≥ 60 s is **UNVERIFIED**.

## Physical test results

| # | Test | Result | Source |
| --- | --- | --- | --- |
| 0 | Divider idle voltage at GPIO4 | 2.99 V ✓ | #202 |
| 1–2 | Idle with/without chip, minutes | No output, no errors ✓ | #202 |
| 3a | Same chip repeatedly | 13 identical frames, 0 errors, min gap 1235.7 ms ✓ | #202 |
| 3b | Chip held ~16 s | Exactly 1 frame ✓ | #202 |
| 3c | Decoded number vs. printed chip number | Match incl. leading zeros ✓ | #202 |
| 4 | Second, different chip | **UNVERIFIED** | — |
| 5 | Hold ≥ 60 s | **UNVERIFIED** | — |
| 6 | Supply current, 9-V supply, scope waveform | **UNVERIFIED** | — |
| 7a | Production driver (#203) on device: real chip frames decoded, unclaimed gate | 7 valid frames, 0 rejected/line errors, all `REJECTED_UNCLAIMED`, nothing stored ✓ | [#203](../../../firmware-esp32/hardware/issue203.md) |
| 7b | Claimed node: real read → persisted observation → BLE | **UNVERIFIED** on device (host-tested) | #203/#13 |
| 8 | Range, orientation, interference in realistic setup | **UNVERIFIED** (#3/#4) | — |
| 9 | Node → PWA → backend end-to-end | Separate (#13) | — |

## Open uncertainties

- Exact model/manufacturer and PCB revision (photos missing).
- Behavior with other chip types (HDX, non-animal FDX-B, data-block flag `1`).
- Lowercase hex was never observed and is rejected; if another unit sends it,
  register a new type instead of widening this decoder.
