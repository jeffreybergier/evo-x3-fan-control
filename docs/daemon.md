# evo-x3-fand — experimental acoustic controller

## Contract

Reduce repeated speed changes during bursty CPU and inference work, not necessarily average noise. The EC still owns fan start/stop, temperature compensation and the 90°C override. A loud emergency spin-up is preferable to software suppressing cooling. No fixed RPM, no slope zero, no writing temperature limits. The controller must never command a lower starting PWM than it found at launch.

1. Read the current manual BIOS curves, CPU temperature and both tachometers once per second. Require the tested EVO-X3 firmware and shared Python CLI lock. Reject an unexpected mode or curve before writes.
2. Track one RPM target for both fans. Raise it normally by at most 30 RPM per second, bypass that limit for high temperatures, hold peaks for 60 seconds and release at 8 RPM per second. Compensate for firmware temperature changes and use each fan's tachometer to trim its own starting PWM. Only change the two start PWM bytes, with readback. Cap commands at 80, the highest confirmed on both fans. The limits apply to targets, not guaranteed physical speeds.
3. Stop on lost sensors, stalled fans under load or external changes. Restore owned changes on normal shutdown. Test with synthetic inputs, a fake EC, recorded workloads and live observation before trying writes.

Build: `make -C daemon`. Test: `make -C daemon test` and `python3 -B -m unittest discover -s tests`. Policy lives in `daemon/controller.h`, Linux I/O and replay in `daemon/main.c`, tests in `daemon/test.c`. No third-party libraries.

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

## How it behaves

The shared RPM target interpolates between 1200 at 50°C, 1500 at 60°C, 2000 at 70°C, 2450 at 75°C, 3000 at 80°C, 3650 at 85°C and 4300 at 90°C. Rise limits are 30 RPM per sample below 75°C, 120 from 75°C, 300 from 80°C and unrestricted from 85°C. Once demand falls, the target holds for 60 samples then falls by 8 RPM per sample. The firmware can still stop the fans at 40°C. If both stop below 50°C the daemon clears the hold to avoid a loud restart.

As temperature falls, the controller can **raise** starting PWM to offset the firmware slope. During normal regulation, each fan holds its command within ±150 RPM of the shared target. Corrections are one or two PWM units, at least three samples apart. An estimate of 35 RPM per PWM unit guides step size and bounds corrections; the estimate filters temperature faster on heating (1/3 per sample) than cooling (1/10). The idle target releases extra PWM toward baseline. Below 500 RPM the controller waits for spin-up before using feedback. At 85°C and above, raw temperature can immediately raise the command regardless of the delay or RPM error. At 90°C and above, normal feedback is suspended, leaving the firmware override in charge. PWM 80 is a raw start setting, not a percentage. The Python CLI's separate editing limit remains 45. If a hard kill leaves a higher value, check cooling and restore your saved BIOS settings by rebooting before trying to edit again.

The cost of fewer large swings can be sustained high RPM. In a five-minute three-session inference test at 60% CPU the first RPM-feedback version averaged about 4100 RPM on Fan 1, versus 3500 before RPM feedback. The newer command limits have been checked in replay, not yet in that live workload. This is a stability tradeoff, not a noise-level measurement. A reading below 500 RPM for either fan for six samples at or above 60°C stops the daemon with an error. Check cooling immediately. This does not replace hardware safeguards.

## Live control (experimental)

Only after reviewing the code and checking observation, with no other EC users and `ec_sys` initially unloaded:

```sh
sudo ./evo-x3-fan-control export > before.json
sudo modprobe ec_sys write_support=1
sudo ./daemon/evo-x3-fand --control   # foreground; Ctrl+C restores the starting PWMs
sudo modprobe -r ec_sys
sudo ./evo-x3-fan-control status
```

Supervise the first run. Do not unload a module owned by another service. The daemon never loads/unloads drivers itself. **Write support is system-wide until disabled or unloaded.** It only writes changed bytes `0x54` and `0x59`, checks the entire curve block after each write, and attempts restoration on SIGINT, SIGTERM, SIGHUP or error. It won't overwrite a start PWM changed externally. A crash, failed I/O or hard kill can leave boosted settings; check against `before.json` before restarting. Stop before suspend. Do not use unattended until tested on your unit.

For an optional supervised systemd session, install the executable as `/usr/local/sbin/evo-x3-fand` and copy `daemon/evo-x3-fand.service` to `/etc/systemd/system/`. Run `sudo systemctl daemon-reload`, manually load the module as above, then `sudo systemctl start evo-x3-fand` instead of the foreground command. Stop with `sudo systemctl stop evo-x3-fand` **before** unloading the module. The example deliberately does not enable boot activation, automatic restart or persistent EC write access.
