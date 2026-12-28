# evo-x3-fand — experimental acoustic controller

## Contract

Reduce repeated speed changes during bursty CPU and inference work, not necessarily average noise. The EC still owns fan start/stop, temperature compensation and the 90°C override. A loud emergency spin-up is preferable to software suppressing cooling. No fixed RPM, no slope zero, no writing temperature limits. The controller must never command a lower starting PWM than it found at launch.

1. Read the current manual BIOS curves, CPU temperature and both tachometers once per second. Require the tested EVO-X3 firmware and shared Python CLI lock. Reject an unexpected mode or curve before writes.
2. Use the current temperature to raise cooling promptly, retain extra airflow for 45 seconds after a burst, then release it slowly. Only change the two start PWM bytes, with readback. Do not chase tachometer lag with a new correction every poll.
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

Both modes print `sample,ec_c,rpm1,rpm2,proposed_start_pwm1,proposed_start_pwm2` without a header. RPM columns are measurements, **not predictions**. Replay assumes stock starting PWM 15. Live modes require BIOS `EVO-X3_V1.01`, Manual PWM, off/start/full 40/50/90°C and slope 1 on both fans. Each fan's starting PWM (15–45) is its own lower bound. Values are read from the EC, not BIOS storage: verify them with the CLI before starting. Both tools use the same exclusive lock, so stop the daemon before invoking the CLI.

## How it behaves

Every second, `controller.h` maps temperature to a starting PWM request. Below 75°C it uses an approximately ten-second exponential average and raises the request at most one unit per sample. At 75°C and above it bypasses smoothing, increasing by up to two units, then five at 80°C. At 85°C it can jump directly to demand, reaching the highest tested **starting PWM** of 45 by 88°C. This is not a 45% duty or a maximum RPM command. The BIOS full-speed threshold stays at 90°C.

After demand falls, hold for 45 seconds, then reduce by one unit every five seconds. This trades some steady noise for fewer abrupt drops. It cannot prevent firmware-induced RPM swings. The tachometers are used to detect stalls, not to chase a target RPM. A reading below 500 RPM for either fan for six samples at or above 60°C stops the daemon with an error. Check cooling immediately. This does not replace hardware safeguards.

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
