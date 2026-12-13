# #203 hardware verification: production UART RFID reader

Bench session 2026-12-05, ESP32-C3 SuperMini on the native USB port (COM9,
re-verified by MAC before flashing), module `MM-RFID-0001` on 5 V, TXD through
the 6.6 kΩ / 9.8 kΩ divider to GPIO4, one real FDX-B chip.

Firmware `569eae2`, development profile (`sdkconfig.defaults;sdkconfig.dev`,
`MM_DEVELOPMENT_BUILD=ON`): production UART reader + #112 GPIO3 button.
Flashed with `flash_board.py` (bootloader, partition table, app only). **No
erase, no factory reset**; node identity and boot counter were preserved
(`boot=12` after flashing). Raw captures stay private outside Git; no chip
number appears in them.

| # | Test | Result |
| --- | --- | --- |
| 1 | Boot diagnostics | `rfid module=MM-RFID-0001 decoder=fdxb-ascii-hex-30 uart=UART1 rx=GPIO4 9600 8N1 receive-only state=ready` ✓ |
| 2 | Idle 25 s after boot, no chip | No reads, no counter line (0 bytes, 0 errors) ✓ |
| 3 | Real chip presented repeatedly (60-s capture) | 7 valid frames decoded, `rejected=0 discarded=0 line_errors=0 overflows=0` ✓ |
| 4 | Unclaimed node gate | Every valid read `REJECTED_UNCLAIMED`, `next=1 stored=0` unchanged — nothing persisted or queued ✓ |
| 5 | Privacy | Capture contains no 15-digit number and no raw frame dump ✓ |
| 6 | GPIO3 demo button in the same build | Coexists at build/boot (log line present, no spurious demo reads with the internal pull-up). No pushbutton is wired to GPIO3 on this board, so a press was not tested — **UNVERIFIED** on device |
| 7 | Claimed node: real read → persisted observation → BLE encoding | **UNVERIFIED** on device (node is unclaimed; claiming needs the PWA/backend flow, #13). Covered by host test `esp32-rfid-uart-reader` |
| 8 | Displayed 15-digit number vs. printed chip number with the production driver | **UNVERIFIED** (firmware never logs IDs; becomes visible after a claimed sync). The identical decoding rule matched the printed number in #202 |
| 9 | Second chip, hold ≥ 60 s, supply current, 9 V, range/orientation | **UNVERIFIED** |

The production image (`sdkconfig.defaults` only) was built locally but not
flashed; CI builds all five variants.
