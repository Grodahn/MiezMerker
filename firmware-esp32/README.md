> Local dev / field tests now default to **FIELD_ALPHA_PHONE_CLOCK** (#195).
> Follow [checkout → claim](../docs/issue195-default-clock-policy.md) for the
> standard path, old SDKCONFIG recovery, risk and explicit signed UTC opt-in.
> Production profiles below remain signed; pair them with a signed PWA build.

# ESP32-C3 SuperMini board port (#108)

Serial boot logs include `firmware_git=<short-commit>[-dirty]`; the existing
10-second `alive` line includes the same ID as `fw=...`. Each build refreshes
this local diagnostic ID, including incremental builds after edits or checkout.
`-dirty` covers staged and unstaged tracked changes across the repository;
untracked files are excluded. Missing Git metadata/tools produce `unknown`.
Unchanged IDs do not rewrite the generated header or force recompilation.
This diagnostic is independent of the existing BLE firmware version.

`idf/` is a flashable **ESP-IDF 6.1 / ESP32-C3 / 4 MB** application. Root
CMake/CTest still builds the portable core, simulator, GATT router and adapter
regressions without an ESP-IDF dependency. The application calls the existing
composition boundary and uses the same Core, NodeIdentityManager, SyncServer,
GattRouter, codec and OfflineAuthSession as the host tests. No capture,
sequence, claiming, authorization or ACK state machine is duplicated.

See [hardware evidence](hardware/issue108.md) for measured results and the
remaining prerequisites. An advertisement or green build alone does not prove
authenticated synchronization. No external RTC or Wi-Fi is initialized; the
production UART RFID reader is described below (#203).

## Windows build and port selection

For the fast host-test → incremental `app` → final full CI loop, optional Windows
ccache, profiling and troubleshooting, use the
[Windows firmware development workflow](../docs/windows-firmware-development.md).
The full-image commands below are image/hardware gates, not a per-edit loop.

For persistent local issuer keys, explicit UTC attestation and a matching firmware
pin, follow [local signed UTC onboarding](../docs/local-onboarding.md).

Use an EIM-activated ESP-IDF 6.1 PowerShell terminal. `idf.py` may be an alias
for `Invoke-idfpy`; do not assume it is an executable. Alternatively
`tools/idf.ps1` configures only its process from the installed EIM paths. Its
`-IdfPath` / `-ToolsPath` options allow another installation location. Tools
must already be installed; this helper does not install or reconfigure Windows.

From the repository root:

```powershell
Get-PnpDevice -PresentOnly -Class Ports | Select-Object Status,FriendlyName,InstanceId
Get-PnpDevice -PresentOnly -Class Bluetooth | Select-Object Status,FriendlyName
$idfPython = 'C:\Espressif\tools\python\v6.1\venv\Scripts\python.exe'
& $idfPython firmware-esp32/tools/serial_capture.py
# Select a present Espressif USB device, then verify chip/model/revision/MAC.
& $idfPython -m esptool --port COM6 chip-id
```

`COM6` below is an **example**, not a default. Do not flash a Bluetooth serial
port or assume a disconnected/stale USB entry is a second board. If port open
fails, close the specific serial monitor using it; do not kill unrelated
Python/terminal processes. Re-list ports after USB re-enumeration.

Production build (explicit configuration prevents accidentally reusing a dev cache):

```powershell
Push-Location firmware-esp32/idf
idf.py --version
idf.py -B build-production -D SDKCONFIG=sdkconfig.local-production `
  -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults' -D MM_DEVELOPMENT_BUILD=OFF build size
# Standard activated IDF workflow, after confirming the selected board:
idf.py -B build-production -p COM6 flash monitor
# Exit monitor with Ctrl+]. Normal flash never needs erase_flash.
Pop-Location
```

For scripted runs, the safer flash wrapper additionally checks chip MAC,
4 MB image settings, permitted image offsets and existing data-partition geometry:

```powershell
# Replace the MAC with the inspected board's hardware MAC, not its Node UUID.
& $idfPython firmware-esp32/tools/flash_board.py --port COM6 `
  --expected-mac 44:b1:76:18:ca:78 --build-dir firmware-esp32/idf/build-production
& $idfPython firmware-esp32/tools/serial_capture.py --port COM6 --reset `
  --seconds 15 --output test-results/board-a-boot.txt
```

Equivalent helper build, without an activated terminal:

```powershell
Push-Location firmware-esp32/idf
& ../tools/idf.ps1 -IdfArguments @('-B','build-production','-D',
  'SDKCONFIG=sdkconfig.local-production','-D','SDKCONFIG_DEFAULTS=sdkconfig.defaults','-D','MM_DEVELOPMENT_BUILD=OFF','build','size')
Pop-Location
```

The SuperMini can remain in ROM download mode after flashing. Output containing
`boot:0x5 (DOWNLOAD(USB/UART0))` / `waiting for download` is not a crash.
The capture helper can attempt an ordinary USB-JTAG hard reset. If still in
download mode, **release BOOT and press RESET once**. Do not repeatedly reflash.

## Durable state and limits

| Partition | Offset | Size | Purpose |
| --- | --- | --- | --- |
| nvs | 0x9000 | 24 KiB | ESP-IDF PHY/system state |
| phy_init | 0xf000 | 4 KiB | PHY |
| factory | 0x10000 | 2 MiB | Application; IDF enforces image size |
| node_state | 0x210000 | 256 KiB | UUID, P-256 scalar/public key, sequence, boot/incarnation, reset journal, ownership/receipt |
| observations | 0x250000 | 1728 KiB | Immutable log, durable high sequence and ACK cursor |

The dedicated NVS partitions survive ordinary reboot and normal application
flashing. They must retain these offsets/sizes on later firmware updates. The
flash helper refuses an incompatible established layout. No data partition is
included in the flashed image; every board creates its own UUID/keypair on
first boot. A load error never provisions replacement identity.

`PersistentIdentity` explicitly serializes bounded fields; it never memcpy's
C++ objects. `PersistentObservations` encodes records with the existing BLE
codec. Version/magic, lengths, identity/sequence consistency and a CRC guard
each blob. NVS atomically replaces a single blob; observation records, durable
high sequence and ACK are one transaction. An interrupted replacement exposes
old or new state, and a failed/ambiguous write latches storage failure until
reload. NVS initialization errors never invoke automatic erase.

For this first board port the log is a **bounded 128-record snapshot**, rewritten
on append/ACK/compaction. This deliberately trades write amplification and
capacity for a simple atomic recovery boundary, bounded RAM and clear failure
semantics. Maximum serialized log is under 17 KiB; the large partition provides
NVS garbage-collection/wear headroom. This is not an unbounded field logger or
a flash-endurance qualification. Full storage rejects capture without deleting
unacknowledged records. Only authenticated explicit compaction can free an
ACKed prefix. Core still reserves sequence before append and reconciles on boot.

Private keys are unique per board and never logged. This USB development port
uses ordinary NVS; physical flash-read resistance/secure boot/flash encryption
are not claimed, and no irreversible eFuses are burned by these instructions.
RNG entropy is enabled during initial provisioning before radio use, then the
active BLE controller supplies hardware entropy. PSA generates/signs P-256
keys; boot verifies that persisted public and private key material match.

## Clock, issuer trust and claiming

`BoardClock` keeps observation capture truthfully `UNKNOWN` (no invented
timestamps) and maintains a separate security-trusted UTC interval
`[lower, upper]` only after a backend-signed, challenge-bound proof verifies
against the independently pinned issuer key (#130, ADR 0017). Fresh boot,
reboot, power loss, timer discontinuity, rollback, expiry or overflow starts
or returns to no trust (fail closed). The interval advances with monotonic
time plus a configured drift bound and finite trust age; credential and claim
receipt authorization requires `lower >= iat && upper < exp` with no grace
period or midpoint fallback. `TimeCorrect` stays protected and never becomes
a pre-auth arbitrary-time setter. Existing timestamps stay immutable.

Provisional transport bound: a time challenge is valid for 30 s of monotonic
uptime (`kChallengeLifetimeMs`). The PWA is untrusted transport only; phone
time never grants trust. The 30 s limit, server-error bound (default 1000 ms),
drift bound (default 5000 ppm), trust age (default 24 h) and sampling
uncertainty (default 2 ms) are explicit configuration assumptions that must
be re-measured for future transports or production calibration.

Provision the deployment's public issuer key independently using
`CONFIG_MM_ISSUER_PUBLIC_KEY_HEX` (130 hex chars, uncompressed P-256
`04 || x || y`) through `idf.py menuconfig`. Obtain it through the trusted
deployment channel, never from an incoming receipt, proof, claim receipt or
unverified issuer endpoint as its own trust anchor. Empty pin fails closed.
No issuer private key or shared device identity belongs in a build image.
The claim receipt's signed `ipk_*` echo must match that pin. Time proofs
additionally require the pinned `kid=miezmerker-issuer-v1`,
`iss=miezmerker` and purpose `node-time-bootstrap`.

Any ready UNCLAIMED board can be registered by an active organization ADMIN
through the PWA's **Napf registrieren** action (#154), in production and DEV.
No BOOT press, power-on gesture, QR code or special role is required.
In signed mode registration forwards a device-signed time challenge and backend-signed
proof when trusted UTC is missing; dev alpha supplies untrusted session phone time. Initial receipt commit requires independently
pinned ES256 verification, policy-specific iat/exp validity and UUID/key binding.
Same-owner delivery remains idempotent. Reconnect/Challenge constructs the
authorizer from the committed owner. All claim characteristics are registered.

Factory reset is a separate, destructive physical action: while the application
is running, hold BOOT for **at least 12 seconds and release**, then within
30 seconds **hold it for at least 12 seconds and release again**. The second
hold must also finish within that window. A short/intermediate hold cancels
confirmation. BOOT held during startup is ignored until first release. This
uses Core's resumable reset journal: rotate UUID/key/incarnation, clear old log
and ACK, then finish the journal. Ordinary RESET and flashing do not do this.
Do not test factory reset on a node whose identity/data must be preserved.

## NimBLE transport

The service/eleven characteristic UUIDs come from the existing registry in
`ble_gatt.hpp`; properties and frames follow `protocol/ble/messages.md`.
Advertising contains the service UUID and generic `MM-Node` name, with four
technical version/flag bytes in 128-bit Service Data (Bluetooth AD type **0x21**;
the protocol document's 0x16 label denotes 16-bit Service Data). No Node ID,
organization, chip, observation or pending count is advertised. A volatile
random BLE address is independent of the durable Node UUID.

One connection is allowed. Recursive mutex serialization protects Core,
identity, NVS, auth and GATT state across the board loop and NimBLE host task.
Disconnect/host reset clears challenges, fragment assemblies, subscriptions and
cached values. Protected reads/writes reject with ATT authorization errors and
cached long-read continuations recheck expiry/authority. Inactive operations
expire after 10 seconds. Auth/receipt envelopes are restricted to their own
characteristics, use the unchanged router assembly, and retain final responses
for read. Read Blob offsets return a stable cached full frame; NimBLE slices it.

MTU is bounded to 23..517; worst-case batch pages are clamped to 1..3 records
and <=512-byte ATT values. With negotiated MTU >=185, whole page notifications
fit MTU-3. At MTU 23, use one-record long reads; no truncated notification is
sent. The existing PWA requests one record and reads responses. Public owner
display hints are shortened at UTF-8 boundaries to the existing v1 field limits
and the 512-byte ATT value bound. The ownership UUID and complete signed/persisted
metadata are retained unchanged.

## Explicit synthetic input and local tests

Build dev separately; default/production has no console command parser, test
vectors or automatic capture:

```powershell
Push-Location firmware-esp32/idf
idf.py -B build-dev -D SDKCONFIG=sdkconfig.local-dev `
  -D 'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.dev' -D MM_DEVELOPMENT_BUILD=ON build size
Pop-Location
# Flash the explicitly selected dev image with flash_board.py, then:
& $idfPython firmware-esp32/tools/serial_capture.py --port COM6 --seconds 15 `
  --command 'synthetic 3' --command status --command crypto-test `
  --output test-results/board-a-capture.txt
& $idfPython firmware-esp32/tools/serial_capture.py --port COM6 --reset --seconds 15 `
  --command status --output test-results/board-a-reset.txt
```

`synthetic 1..16` is bounded and local. IDs are `SYNTHETIC-MM-<reserved next
sequence>`, unmistakably test data, and pass through `Core::record_chip_read`
and actual NVS. `status` reports identity/key fingerprint, next/stored/ACK and
an immutable-log digest without printing chips/private keys. `reboot` is a
normal restart. `crypto-test` exercises separate verifier instances with public
golden vectors and a fixed *test* time, plus real device signing; it never
sets the board clock or authorizes GATT. There is no BLE injection endpoint.

For reset-during-capture recovery (does **not** prove electrical power-loss):

```powershell
& $idfPython firmware-esp32/tools/serial_capture.py --port COM6 --seconds 15 `
  --command 'synthetic 16' --interrupt-after-ms 30 --output test-results/board-a-interrupt.txt
```

Reboot must retain all previously committed observations, unique monotonic
sequences and key/UUID. A gap for an interrupted reservation is allowed. Compare
status/digest across ordinary resets and generate another observation afterward.
Never count an unexecuted command as a successful persistence check.

BLE tools use an isolated environment, not a machine-wide installation:

```powershell
python -m venv build/hil-venv
& build/hil-venv/Scripts/python.exe -m pip install -r firmware-esp32/tools/requirements-hil.txt
& build/hil-venv/Scripts/python.exe firmware-esp32/tools/ble_hardware_test.py
& build/hil-venv/Scripts/python.exe firmware-esp32/tools/ble_hardware_test.py `
  --node-id '<UUID from the selected board USB log>' --output test-results/board-a-ble.json
```

The test matches the expected public Node UUID before test writes, enumerates
all characteristics, rejects unauthenticated operations and malformed credentials,
then reconnects to verify fresh challenges/security cleanup. It does not claim
authorized transfer/ACK, Android tests or two-board tests.

For Android nRF Connect: scan for the service UUID above, connect, enumerate
...5b01 through ...5b0b, read Info/Owner/Challenge, attempt Status/Batch/Ack/Time
unauthenticated (expect rejection), disconnect/reconnect and repeat. Once trusted
UTC, issuer pin, direct ADMIN registration and legitimate AppDevice credentials exist,
use the existing Android PWA collector for signed Node proof, observation transfer,
IndexedDB persistence before ACK, lost-ACK retransmission and duplicate-free retry.
Do not disable auth to complete that checklist.

## Second board and hardware-independent verification

Board B is not assumed connected. Repeat port listing/chip identification,
record its hardware MAC, select its own COM port, and use the same flash/capture
scripts with **that** MAC/Node UUID and separate output paths. First boot must
show a different Node UUID/key fingerprint and independent next sequence/store.
Do not copy NVS images between boards. Generic BLE names are intentionally the
same; test selection uses each UUID, not names/MAC as application identity.
This prepares real multi-node tests in #76 without changing PWA orchestration.

Host regression (configure/build first):

```powershell
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
python scripts/test.py firmware
cmake -S firmware-esp32/tests -B build/offline-auth -DCMAKE_BUILD_TYPE=Release
cmake --build build/offline-auth --parallel
python scripts/test.py firmware --build-dir build/offline-auth --label auth
```

`esp32-board-adapters` covers serialization, old/new ambiguous commits,
reserve/append failure, reboot, bounded/full storage, ACK/compaction failure,
reset recovery, malformed state, MTU bounds and cached authorization. These
are host fault models, not measurements of flash power interruption. Existing
Root/CI protocol, simulator/auth/lifecycle regressions remain intact. The new
ESP32 CI builds production and dev with a pinned IDF 6.1 image and checks
configuration/image/partition sizes; GitHub-hosted CI has no USB/BLE access.

## Development pushbutton RFID reader (#112)

Wiring: **GPIO3 -> normally open pushbutton -> GND**. The internal pull-up gives
HIGH while open; pressed is LOW. No external voltage is needed. Use the header
pad labelled `3`, not physical header position 3. In this board configuration,
GPIO9 is reserved for BOOT/reset, 18/19 for native USB, 2/8/9 are strapping
pins, flash uses 12-17, and no ADC/RTC/UART reader occupies GPIO3. This matches
[Espressif's pin restrictions](https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32c3/schematic-checklist.html)
and ESP-IDF C3 GPIO definitions. Actual wiring inspection and physical acceptance
are recorded separately in [#112 verification](hardware/issue112.md).

Default/release builds contain no button adapter or chip generator. Both the
separate CMake profile `MM_DEVELOPMENT_BUILD=ON` and `CONFIG_MM_DEV_GPIO_RFID=y`
are required. Release (`MM_DEVELOPMENT_BUILD=OFF`, default) rejects either GPIO
or existing synthetic console input even with a stale dev sdkconfig. Keep build
directories separate. [Release gate #113](https://github.com/Grodahn/MiezMerker/issues/113)
remains mandatory. Pin `CONFIG_MM_DEV_GPIO_RFID_PIN` defaults to 3; strapping/BOOT,
USB and flash pins are rejected. Recheck conflicts before selecting another pin.
GPIO-only dev builds can enable the button in menuconfig with console commands off.

```powershell
Push-Location firmware-esp32/idf
& ../tools/idf.ps1 -IdfArguments @('-B','build-dev','-D',
  'SDKCONFIG=sdkconfig.local-dev','-D','SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.dev',
  '-D','MM_DEVELOPMENT_BUILD=ON','build','size')
Pop-Location
# List current ports and verify chip/MAC, then use flash_board.py as above.
# Never erase or factory reset; GPIO3 is separate from BOOT/GPIO9.
```

The existing 25 ms board loop polls `DevButtonReader` under the same state mutex
as BLE and storage. Both HIGH release and LOW press must be stable for 50 ms
(observed latency 50-75 ms plus scheduling/storage delay). Short LOW spikes are
ignored; short HIGH bounces cannot rearm. Held-at-boot input is ignored until a
stable release. Each press consumes one capture attempt, including rejected,
full, I/O or debounced results. Holding never retries.

`BoardRandom::fill_random` uses hardware `esp_fill_random` after BLE starts.
Rejection sampling chooses among the literal strings **"1", "2", "3", "4", "5"**.
`Core::poll_reader` passes the selected string unchanged to `record_chip_read`.
A real reader can implement the same `RfidReader` port without changing capture,
storage, synchronization or backend logic.

Logs give the named capture result, claimed state, `clock=UNKNOWN` and
`attribution=UNCONFIRMED`. The firmware cannot inspect backend deployment history.
An unclaimed Node drops RFID inputs without buffering or reserving sequences.
GPIO3 and synthetic commands share the Core gate; diagnostics omit chip IDs.
The mock reader retains no selected chip after returning a consumed input.
`RECORDED` means durable NVS append. Repeating a chip within **2000 ms of that
chip's last recorded read** returns `DEBOUNCED`, allocates no sequence and does
not refresh the window. Intervening other-chip reads do not remove its window.
No alternate-cat selection or production deduplication change is made.

UUID/key, reserve-before-append sequences, immutable records, ACK/retry, bounded
storage and reboot reconciliation remain unchanged. UNKNOWN UTC stays absent.
No organization/site identifiers or backend writes are added. Trusted UTC (#4),
independent issuer pin, administrator claiming, valid NodeDeployment and legitimate
AppDevice credentials remain required for attributed Android sync. Upload time
cannot repair unknown historical time. Backend gap aggregation can combine reads.

Focused test after host configure/build:

```powershell
python scripts/test.py firmware --build-dir build/portable --test '^esp32-dev-button-reader$'
```

Tests cover active LOW, both bounce edges, long holds, boot-held suppression,
all RNG byte outcomes/rejection, core deduplication, exact BLE record chip bytes,
unclaimed capture with absent UTC, sequence and persistent-adapter reconstruction.
Existing adapter/auth/ACK/recovery regressions protect downstream behavior.
Hardware-free GPIO samples do not count as physical button acceptance.

## Production UART RFID reader (#203)

Real FDX-B reader behind the existing `RfidReader` port. The **module type** is
selected explicitly from the [RFID module registry](../hardware/rfid-modules/README.md);
the **RX GPIO** is separate board configuration. `sdkconfig.defaults` enables it
for production, dev, field-alpha and signed-dev (not for `uart-diag`, which owns UART1):

```text
CONFIG_MM_RFID_UART_READER=y
CONFIG_MM_RFID_MODULE_ID="MM-RFID-0001"   # decoder fdxb-ascii-hex-30, 9600 8N1
CONFIG_MM_RFID_UART_RX_PIN=4              # SuperMini GPIO4 behind the 6.6k/9.8k divider
```

An empty module ID fails configure, an unknown ID fails the build, and RX pins
that are strapping/BOOT (2/8/9), outside GPIO0–10, equal to the #112 button pin
or combined with the #202 diagnostics are rejected at configure and compile time.
Boot logs only the configuration, e.g.
`rfid module=MM-RFID-0001 decoder=fdxb-ascii-hex-30 uart=UART1 rx=GPIO4 9600 8N1 receive-only state=ready`.

- UART1 receive-only (no TX pin), 1024-byte driver ring buffer, input flushed at
  start. The main loop polls it **non-blocking** (≤ 256 bytes per iteration) and
  hands at most one canonical 15-digit ID per poll to `Core::poll_reader`; no
  extra task, no queue of chip IDs. Debounce, claim gate, sequences, NVS,
  `clock=UNKNOWN`, BLE/ACK and backend paths are unchanged.
- The decoder (`src/rfid_uart_reader.cpp`) accepts only complete 30-byte STX/ETX
  frames with a valid XOR checksum and complement, uppercase hex digits, `0`/`1`
  flags and FDX-B/15-digit ranges; everything else is dropped and the framer
  resynchronizes on the next STX. UART overflow/framing/parity/break events
  flush the input and discard partial frames.
- Logs contain capture results and counters (`rfid frames=… rejected=…
  line_errors=… overflows=…`, only when changed) but **never chip numbers or
  raw frames**. Raw dumps exist only in the #202 development diagnostics.
- The module sends one frame per presentation, so visit duration is not
  observable; no events are synthesized (see the module card).

```powershell
python scripts/test.py firmware --config Release --test '^esp32-rfid-uart-reader$'
```

## Development raw UART reader diagnostics (#202)

Receive-only UART sniffer for the real 134.2-kHz FDX-B reader module, used to
determine baud rate, format and frame layout from **real received bytes** before
any parser exists. Wiring (5-V `TXD` through a 6.6 kΩ / 9.8 kΩ divider to
**GPIO4**), safety limits, bench procedure and results live in
[hardware/rfid-spike](../hardware/rfid-spike/README.md); physical results are
UNVERIFIED until recorded there.

Only explicit development builds contain it: `MM_DEVELOPMENT_BUILD=ON` plus
`CONFIG_MM_DEV_UART_DIAG=y` from the separate `sdkconfig.uart-diag` profile.
Release configure rejects the flag; production images contain no sniffer code
(CI checks config and symbols for every variant). The RX pin
(`CONFIG_MM_DEV_UART_DIAG_RX_PIN`, default 4) is rejected at configure and
compile time when it is a strapping/BOOT pin or equals the #112 GPIO button pin,
so the GPIO3 mock keeps working in the same build.

```powershell
Push-Location firmware-esp32/idf
& ../tools/idf.ps1 -Ccache -IdfArguments @('-B','build-uart-diag','-D',
  'SDKCONFIG=sdkconfig.local-uart-diag','-D',
  'SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.dev;sdkconfig.uart-diag',
  '-D','MM_DEVELOPMENT_BUILD=ON','build')
Pop-Location
# Flash with flash_board.py --build-dir firmware-esp32/idf/build-uart-diag (no erase).
```

A separate low-priority task owns UART1 (no TX pin) and blocks on the IDF event
queue; it never takes the board state mutex and never calls `Core`, storage,
BLE or HTTP. Frames are delimited by an idle gap, split at 64 bytes, annotated
with overflow/framing/parity/break flags and dumped as HEX+ASCII on the local
USB console at most `CONFIG_MM_DEV_UART_DIAG_MAX_FRAMES_PER_SEC` times per
second; a 10-s stats line reports counters and the RX idle level. Frames can
contain real chip numbers: keep logs private and mask IDs when sharing.

```powershell
python scripts/test.py firmware --config Release --test '^esp32-dev-uart-diag$'
```

The host test covers gap delimitation, loss-free splitting, error attribution
(including errors without bytes), rate limiting and exact formatting. Synthetic
bytes never confirm a reader protocol.
