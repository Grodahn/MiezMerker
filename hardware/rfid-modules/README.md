# RFID module type registry (#203)

Animal-chip reader modules often arrive without a reliable manufacturer, model
or datasheet. This registry decouples **what a physical module is and how it
was measured** from **how the firmware talks to it**. Each module *type* gets a
stable ID and a card with photos, wiring, electrical facts, protocol and test
evidence. The firmware selects its decoder from that ID only.

- A type ID is **not** a board serial number: identical, demonstrably
  compatible units share one ID.
- An ID never changes meaning. When a revision, marking or measured behavior
  differs, register a **new** type (or mark the card `UNVERIFIED`) instead of
  assuming compatibility from similar-looking photos.
- No backend, OTA or web-UI registry exists; the choice is local node build
  configuration.

## Index

| Type ID | Short description | Decoder profile | UART | Status |
| --- | --- | --- | --- | --- |
| [`MM-RFID-0001`](MM-RFID-0001/README.md) | 134.2-kHz FDX-B reader, `+5–9V/GND/TXD/RXD/ANT1/ANT2`, unsolicited 30-byte STX/ETX frames | `fdxb-ascii-hex-30` | 9600 8N1, 5-V TTL, TX only | Protocol and one real chip **confirmed**; photos, 2nd chip, long hold, current **open** |
| [`MM-RFID-0002`](MM-RFID-0002/README.md) | Taidacent 134.2-kHz FDX-B candidate (Alibaba 60509169480) | Not assigned | Supplier claims TTL/UART; unmeasured | **UNVERIFIED**; bench and coil characterization pending #211 |

## Module type vs. board configuration

| Belongs to the **module type** (this registry) | Belongs to the **node board** (Kconfig) |
| --- | --- |
| Supply range, TXD logic level, baud/format, frame layout, checksum, decoder profile | Which ESP32 GPIO receives TXD (`CONFIG_MM_RFID_UART_RX_PIN`, SuperMini default **GPIO4** = UART1 RX) |
| Required level adaptation (e.g. divider for 5-V TXD) | The actual divider/level shifter fitted on the node |

GPIO4 is our ESP32-C3 SuperMini wiring, **not** a property of any module. A
software profile **cannot** fix wrong voltage levels or wiring: check the
card's reference circuit with a multimeter before connecting a module.

## Selecting a module in firmware

`firmware-esp32/idf/sdkconfig.defaults` (all production/development profiles
except the UART1-owning `uart-diag` profile):

```text
CONFIG_MM_RFID_UART_READER=y
CONFIG_MM_RFID_MODULE_ID="MM-RFID-0001"
CONFIG_MM_RFID_UART_RX_PIN=4
```

- The ID maps to exactly one decoder/UART profile in
  `firmware-esp32/include/miezmerker/rfid_uart_reader.hpp` (`module_registry`).
  Matching is exact and case-sensitive.
- An empty ID fails CMake configure; an unknown/unsupported ID fails the build
  (`static_assert`). There is no autodetection and no fallback decoder.
- The RX pin is rejected at configure and compile time if it is a strapping/BOOT
  pin (2/8/9), outside GPIO0–10 (USB 18/19, flash), equal to the #112
  development button pin, or if the #202 raw UART diagnostics (also UART1) are
  enabled.
- Boot log (no chip data):
  `rfid module=MM-RFID-0001 decoder=fdxb-ascii-hex-30 uart=UART1 rx=GPIO4 9600 8N1 receive-only state=ready`

## Registering a new module type

1. **Pick the next free ID** (`MM-RFID-0002`, …) and create
   `hardware/rfid-modules/<ID>/README.md` from the `MM-RFID-0001` card layout.
   Never reuse or renumber an ID.
2. **Photos:** add real, sharp `front.jpg` and `back.jpg` (markings, PCB
   revision, antenna pads). Do not invent images; if missing, keep the
   "open evidence" row. Do not photograph chip labels with real numbers.
3. **Identification:** record visible markings and the supplier only if known.
   Never invent a manufacturer or model.
4. **Electrical check before connecting the ESP32:** pinout, supply range and
   tested supply, TXD idle level vs. GND (multimeter), polarity (TTL idle HIGH
   vs. RS-232), and the adaptation needed to reach ≤ 3.3 V at the GPIO.
5. **Measure the protocol** with the #202 development diagnostics
   (`sdkconfig.uart-diag`, see [`../rfid-spike/README.md`](../rfid-spike/README.md)):
   baud/format, frame length and boundaries, checksum, digit order, repeat
   behavior, idle/no-tag output. Keep raw captures private; mask ID bytes.
6. **Decide the decoder:**
   - Protocol byte-for-byte identical to an existing profile (same format,
     framing, checksum, encoding) → add a `module_registry` entry pointing to
     that existing decoder profile.
   - Different protocol → add a new `DecoderProfile`, decoder and host tests
     with synthetic/anonymized frames, then the registry entry. No speculative
     decoders from unmeasured assumptions.
7. **Prove it:** focused host tests, then a real read compared to the chip's
   printed number. Mark everything not physically measured as `UNVERIFIED`.
8. Add the row to the index above.

## Privacy

Cards, fixtures and photos never contain a real animal chip number. Use
synthetic IDs (country `999` = ISO 11784 test code) or masked captures.
