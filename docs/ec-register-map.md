# GMKtec EVO-X3 EC observations

Observed on one Ryzen AI Max+ 395 system with BIOS `EVO-X3_V1.01`. These are reverse-engineered offsets, not a vendor specification. Do not use the EVO-X2 register map. The ACPI DSDT names the tachometer fields but skips the curve bytes. Linux `ec_sys` exposes the underlying bytes through `/sys/kernel/debug/ec/ec0/io`.

| Setting | Fan 1 | Fan 2 | CLI policy (decimal) |
|---|---|---|---|
| Off temperature (°C) | `0x51` | `0x56` | 35–45 |
| Start temperature (°C) | `0x52` | `0x57` | 40–50 |
| Full-speed temperature (°C) | `0x53` | `0x58` | 70–90 |
| Start PWM (raw) | `0x54` | `0x59` | 15–45 |
| Slope (raw) | `0x55` | `0x5A` | 1–5 |
| RPM, big-endian | `0x76–77` | `0x79–7A` | read only |

- `0x50`: 3 in Manual PWM Mode, 2 apparently automatic. Never written. Automatic mode may report zero curve bytes; these are not the effective automatic curve.
- `0x70`: CPU temperature estimate in whole degrees Celsius, consistent with k10temp.
- `0x7C`: associated with power policy; not treated as fan duty.

Both BIOS curves showed `45 50 80 15 5` (decimal) and the EC contained that sequence twice. The first block was confirmed by changing slope 5 → 1 at about 72°C: Fan 1 slowed from 4244 to 1925 RPM while Fan 2 stayed near 4340. Returning to 5 reversed it. A combined change to 35/40°C and start PWM 45 started Fan 1 at idle (0 → 3569 RPM) without starting Fan 2. Changing full-speed temperature alone from 80 to 70 read back successfully but had no visible effect at the time. Separate sweeps confirmed Fan 2 responds to its own block. With slope zero each fan independently held nearly constant speeds across temperature changes and responded to starting PWM through 100. The optional V4.5 daemon temporarily uses these values and sets both off/start pairs to 20/25°C (`0x14/0x19`) during active cooling and cooldown, outside the Python CLI editing window. The full-speed thresholds stay at 90°C. See [daemon calibration and caveats](daemon.md#how-it-behaves). The exact PWM formula and individual effects of every byte remain unverified. A steeper slope increases cooling more quickly; PWM units are not assumed to be percentages.

The Python CLI bounds are a restricted editing window based on observations, not a guarantee that every combination is safe. Off must be lower than start, and start lower than full speed. The tool refuses edits if either current curve is outside this window. It rejects writes at an EC reading of 0 or ≥85°C and checks temperature and curve readback once per second during timed edits. This does not replace independent monitoring.
