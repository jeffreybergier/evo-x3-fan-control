# evo-x3-fand — experimental acoustic controller

## Contract

Reduce repeated speed changes during bursty CPU and inference work, not necessarily average noise. V4.5 uses slope zero and calibrated starting PWM. Both off/start pairs are 40/50°C at idle and temporarily 20/25°C while regulating or cooling down. The daemon never changes the 90°C full-speed thresholds. A loud emergency spin-up is preferable to software suppressing cooling. **If software stops responding, a fan can stay at low speed until the firmware override.** The controller must never command a lower starting PWM than it found at launch.

1. Read the current manual BIOS curves, CPU temperature and both tachometers once per second. Require the tested EVO-X3 firmware and shared Python CLI lock. Reject an unexpected mode or curve before writes.
2. Track one RPM target for both fans. Raise it normally by at most 30 RPM per second, bypass that limit for high temperatures, hold peaks for 20 seconds and release at 30 RPM per second. Use separate calibration tables and tachometer trims. Write only off/start temperatures, starting PWM (15–100) and slope, verifying the complete configuration after every command. The limits apply to targets, not guaranteed physical speeds.
3. Stop on lost sensors, stalled fans under load or external changes. Restore owned changes on shutdown with a separate recovery process for controller crashes. Test with synthetic inputs, a fake EC, recorded workloads and live observation before trying writes.

Build: `make -C daemon`. Test: `make -C daemon test` and `python3 -B -m unittest discover -s tests`. Policy lives in `daemon/controller.h`, Linux I/O and replay in `daemon/main.c`, tests in `daemon/test.c`. No third-party libraries. Build on Linux with a libc exposing `<sys/pidfd.h>`, `pidfd_open` and `pidfd_send_signal`. Control refuses to start without a working pidfd.

## Try it without writes

From the repository root, `--replay` reads one sample per second from stdin (integer EC temperature, Fan 1 RPM, Fan 2 RPM). No privileges or hardware needed. Example for CSV files starting with `seconds,phase,cpu,gpu,ssd,ec,fan1,fan2`:

```sh
awk -F, 'NR>1 {print $6,$7,$8}' recording.csv | ./daemon/evo-x3-fand --replay
```

Live observation on the supported machine, assuming `ec_sys` was not already loaded:

```sh
sudo modprobe ec_sys write_support=0
sudo ./daemon/evo-x3-fand --observe   # Ctrl+C to stop
sudo modprobe -r ec_sys
```

Both modes print `sample,ec_c,rpm1,rpm2,proposed_start_pwm1,proposed_start_pwm2,target_rpm` without a header. RPM columns are measurements, **not predictions**. Replay assumes stock starting PWM 15. Live modes require BIOS `EVO-X3_V1.01`, Manual PWM, off/start/full 40/50/90°C and slope 1 on both fans. Each fan's starting PWM (15–45) is its own lower bound. Values are read from the EC, not BIOS storage: verify them with the CLI before starting. Both tools use the same exclusive lock, so stop the daemon before invoking the CLI.

## Read-only dashboard

After each successful control sample the daemon atomically replaces `/run/evo-x3-fand-telemetry.json` (0644). `timestamp` is Unix time in seconds, `ecTemperature` is in °C, `targetRpm` is the shared target, and `history` contains up to 60 one-second `[fan1, fan2]` RPM pairs, oldest first. The last pair is the current reading. This is best-effort output, not a control interface. Check service state and reject stale data (older than five seconds); a crash may leave a snapshot behind. Normal shutdown removes it. Neither replay nor observation publishes data.

## How it behaves

All APU power modes use the same temperature curve. The shared demand curve interpolates between 1100 RPM at 50°C, 1500 at 60°C and 1800 at 70°C, then steps to a **2100 RPM plateau from 71 through 83°C** to avoid dwelling near the observed 2000 RPM resonance. After reaching 71°C, the plateau remains the minimum demand until the EC cools to 68°C or below, so added airflow does not immediately undo the speed increase. Demand rises to 2300 at 84°C, 2700 at 85°C, 3100 at 86°C, 3500 at 87°C, 4100 at 88°C and 4300 at 90°C. The plateau is not a speed cap: a previous hotter peak can keep the target higher during the hold and cooldown. The first sample starts at current demand rather than ramping from cold on a hot machine. Rise limits are 30 RPM per sample below 75°C, 120 from 75°C, 300 from 80°C and unrestricted from 85°C. Once demand falls, the target holds for 20 samples then falls by 30 RPM per sample, never below current demand. From 4300 to 1100 RPM that takes 127 samples including the hold, if demand stays low.

In `--control`, reaching 50°C switches both fans to 20/25°C off/start. This keeps the EC evaluating PWM as the machine cools below 50°C. The controller keeps these thresholds during the hold and release. At or below 40°C, once the target reaches 1100 RPM and both tachometers are near or below their calibrated starting speeds (150 RPM allowance before PWM rounding), it restores 40/50°C and lets firmware stop the fans. A new burst during cooldown uses the normal rise policy. If both stop below 50°C the daemon clears the hold and restores idle thresholds to avoid a loud restart. Observation and replay report PWM proposals only; neither writes thresholds.

The daemon interpolates each fan's measured slope-zero RPM table to select a raw PWM. The steady-state trim changes by one unit per ten settled samples outside ±75 RPM, bounded to ±3. This delay does not apply to target changes. Idle, tach readings below 500 RPM and maximum commands reset trim. At 90°C or above, both commands immediately become 100. The 4300 RPM target means maximum effort, not guaranteed speed.

Calibration on one EVO-X3, one fan at a time, gave 4126/4122 RPM at PWM 90 and 4269/4236 at PWM 100. Results varied between sweeps. Both fans accelerated independently at a temporarily lowered 70°C full-speed threshold with slope zero. This does **not** establish the response at 90°C with both slopes zero. Replay and observation cannot verify closed-loop cooling.

In a V4.2 live cooldown, the EC read back falling start PWM (100 to 63), but both fans remained above 4100 RPM until near the 30°C stop threshold. Lowering the off threshold delayed the abrupt stop without producing a gradual slowdown. Readback does not guarantee the requested speed, especially below the start temperature. With 20/25°C, individual sweeps confirmed both fans responded to PWM reductions at idle temperatures. The exact switching points at 20°C and 25°C have not been tested.

The cost of fewer large swings can be sustained high RPM. In a five-minute three-session inference test at 60% CPU the first RPM-feedback version averaged about 4100 RPM on Fan 1, versus 3500 before RPM feedback. The first V4 live run spent 296 of 298 load samples at PWM 100 on both fans, peaking at 97.75°C CPU temperature. Stable speed at saturation does not establish cooling headroom. This is a stability tradeoff, not a noise-level measurement. A reading below 500 RPM for either fan for six samples at or above 60°C stops the daemon with an error. Check cooling immediately. This does not replace hardware safeguards.

## Live control (experimental)

Only after reviewing the code and checking observation, with no other EC users and `ec_sys` initially unloaded:

```sh
sudo ./evo-x3-fan-control export > before.json
sudo modprobe ec_sys write_support=1
sudo ./daemon/evo-x3-fand --control   # foreground; Ctrl+C requests restoration
sudo modprobe -r ec_sys
sudo ./evo-x3-fan-control status
```

Supervise the first run. Do not unload a module owned by another service. The daemon never loads/unloads drivers itself. **Write support is system-wide until disabled or unloaded.** It establishes both starting PWMs (`0x54`, `0x59`) before setting slopes (`0x55`, `0x5A`) to zero. It lowers off (`0x51`, `0x56`) before start (`0x52`, `0x57`), and raises start before off. SIGINT, SIGTERM, SIGHUP or errors trigger immediate restoration of slopes before lowering PWM, then restoration of start and off. This bypasses gradual cooldown. Restoration checks mode and byte ownership and verifies the final block. Do not run another EC writer.

In control mode a child inherits the lock and EC descriptor. The controller sends it the intended change before each write and the confirmed state each cycle. On socket closure, including controller-only SIGKILL, the child checks and attempts to restore owned settings. Guard loss makes the controller stop on its next failed send. After five seconds without a journal message, the guard uses a pidfd to send SIGKILL only to the original controller. It waits for socket EOF before restoring, so a blocked controller cannot resume writing over recovery. **This is not a hardware watchdog.** Blocked kernel I/O can delay EOF indefinitely. A frozen guard, simultaneous loss of both processes, external changes or failed EC access can leave slope zero active. Stop before suspend. Supervise live use. If restoration fails, stop workloads, check cooling and reboot to reload BIOS curves; verify against `before.json`. The Python CLI deliberately refuses edits outside its narrower range.

## systemd service

This is an alternative to manual `modprobe` and foreground control. Start with `ec_sys` **unloaded**. Do not run other EC utilities during the session. The service is opt-in, not an unattended deployment guarantee. On Arch it needs systemd, `/usr/bin/python3`, `/usr/bin/modprobe`, debugfs and the build prerequisites above. Review the installed paths below before replacing anything. Stop an earlier version before upgrading.

```sh
make -C daemon test
python3 -B -m unittest discover -s tests
sudo ./evo-x3-fan-control export > before.json
sudo make -C daemon install
sudo systemctl daemon-reload
sudo systemd-analyze verify /etc/systemd/system/evo-x3-fand.service
# Separate, supervised activation. The install step does not start anything.
sudo systemctl start evo-x3-fand
systemctl status evo-x3-fand
sudo journalctl -b -u evo-x3-fand --no-pager
```

The pre-start helper checks DMI and refuses a preloaded module. It loads `ec_sys` with system-wide writes enabled for this session only. The controller checks DMI, baseline curves and the write flag again. Only the module helpers get module privileges. The post-stop helper attempts to disable writes and unload the module it claimed, including on startup failure. Do not manually swap or unload it while the service is active. The shared lock excludes the fan CLI. The power helper does not use this lock.

**First-run acceptance:** monitor CPU temperature and both physical fans under light load, then confirm cooldown. Stop and check the journal and exact original curves before relying on longer sessions:

```sh
sudo systemctl stop evo-x3-fand
sudo journalctl -b -u evo-x3-fand --no-pager
test ! -e /sys/module/ec_sys || echo 'Check ec_sys ownership and write support immediately'
sudo /usr/local/sbin/evo-x3-fan-control export > after.json
diff -u before.json after.json
```

An active unit is not proof that the fans are cooling. On any failure, stop heavy work, check the journal and verify restoration. If the module remains, check `/sys/module/ec_sys/parameters/write_support`; do not unload someone else's module. Reboot if the baseline cannot be confirmed. Never start a second controller to recover the first. The unit requests a stop before `sleep.target`; check it after resume and explicitly start again only after verifying the baseline. No automatic restart, boot activation or automatic resume. The guard and module cleanup cannot protect against all crashes or suspend paths.

For packaging use `make -C daemon install DESTDIR=/path/to/staging`. To uninstall, first stop and verify as above, then remove only files installed by this target:

```sh
sudo rm /etc/systemd/system/evo-x3-fand.service /usr/local/libexec/evo-x3-ec-module
sudo rm /usr/local/sbin/evo-x3-fand /usr/local/sbin/evo-x3-fan-control
sudo systemctl daemon-reload
```

The optional APU tools are installed and removed separately.
