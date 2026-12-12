# MM-RFID-0002 — Taidacent 134.2-kHz FDX-B candidate

**UNVERIFIED — supplier listing and illustrations only.** No sample has been
identified or measured. This ID documents the candidate, not an enabled
firmware selection. Do not equate it with MM-RFID-0001 or WL-134.

| Field | Evidence |
| --- | --- |
| Source | Shenzhen Taida Century Technology (Taidacent), [Alibaba item 60509169480](https://www.alibaba.com/product-detail/Taidacent-Long-Range-ISO11784-85-FDX_60509169480.html) |
| Air interface | Supplier claims 134.2 kHz, ISO 11784/11785 FDX-B and EM4305. Not bench-verified. |
| PCB and revision | Supplier [board photo](https://s.alicdn.com/%40sc04/kf/H2cce733d756c423198aea233dc9274aaE.jpg) and [board with coil photo](https://s.alicdn.com/%40sc04/kf/H7cb46638f5f1400fbac9dbc68a247905k.jpg); actual unit, markings, revision and front/back photos **OPEN**. Photos do not establish bundle contents. |
| Pinout and power | **UNVERIFIED** for the purchased revision. Identify pads, check supply limits and measure current before use. |
| UART | Supplier claims TTL/UART; TX voltage, baud, framing, checksum, repeat behavior and decoder compatibility **UNVERIFIED**. Do not connect to ESP32-C3 before measuring TX and choosing safe level adaptation. |
| Firmware decoder | None assigned. Do not select this ID in Kconfig until compatibility is demonstrated. |
| Bench evidence | Pending [#211](https://github.com/Grodahn/MiezMerker/issues/211). |

## What the antenna drawing actually shows

The supplier's [USB application drawing](https://s.alicdn.com/%40sc04/kf/H6f617fc02f5f4e008279a1e05ebdfa2cs.jpg)
shows an external antenna coil (component L1) across the module's antenna
terminals (labelled L1 and L2, pins 7 and 8 in that drawing). No inductance
is specified for that coil. The labelled **330 µH (220–330 µH option)**
is the **supply filter inductor** (component L2), not the RF coil. The drawing
shows the module as a block, not its internal matching circuit; its pin numbers
are not a verified mapping to the purchased PCB.

Missing: target antenna inductance and tolerance, acceptable series resistance/Q
and driver load, reference winding specification, and whether or how to retune
with internal or external capacitance. Do not borrow the WL-134's coil value.

## Next evidence

1. Obtain the exact reader revision with a known compatible antenna. Record
   the actual hardware and supplier data separately.
2. Measure the reference coil off-board: inductance near 134.2 kHz with the
   actual measurement frequency noted, DCR and, if available, ESR/Q near
   operating frequency; record geometry, lead length and winding details.
3. Establish stable reads with the reference coil and a 2 × 12 mm FDX-B glass
   test tag. Compare the wound halo in its installed bowl geometry using the
   repeatable presentation matrix in #211. Record the tuned system response,
   driver load and read results, not just the coil's nominal inductance.
4. Save the verified pinout, safe ESP wiring, anonymized UART details and
   reproducible winding recipe here after testing. No real chip IDs in
   photos, logs or fixtures.
