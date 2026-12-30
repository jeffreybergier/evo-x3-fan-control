# evo-x3-fan-control

> [!CAUTION]
> ## Entirely vibe coded with Astra 6.3
>
> **No human has reviewed the code or this README.** This tool runs as root and can change how your computer cools itself. Use at your own risk.

Experimental Linux fan curve control for the GMKtec EVO-X3. One Python 3.9+ executable, standard library only. No pip, daemon, custom driver or build. Requires root, `modprobe`, kernel `ec_sys` and mounted debugfs. Only `EVO-X3_V1.01` is supported. Select **Manual PWM Mode** in BIOS before editing. The firmware still controls speed; this is not a fixed-RPM controller.

## Usage

Review the script before running it as root. Download `evo-x3-fan-control` and `chmod +x evo-x3-fan-control`, or use the executable in this checkout.

```sh
sudo ./evo-x3-fan-control status
sudo ./evo-x3-fan-control status --json
sudo ./evo-x3-fan-control monitor --interval 2
sudo ./evo-x3-fan-control export > original.json
sudo ./evo-x3-fan-control set --fan 1 --slope 3 --dry-run
sudo ./evo-x3-fan-control set --fan 1 --slope 3 --duration 10
sudo ./evo-x3-fan-control set --fan all --off-temp 45 --start-temp 50 --full-temp 80 --start-pwm 15 --slope 5 --dry-run
sudo ./evo-x3-fan-control apply original.json --dry-run
```

Remove `--dry-run` to write. `--fan` accepts `1`, `2`, `all`. Both `apply` and `set` accept `--duration SECONDS` for temporary changes. Without it, the curve stays in the EC until changed or reset by firmware. Reboot persistence isn't guaranteed. `monitor --json` outputs one JSON object per line. Ctrl+C stops monitoring. Export before editing; keep a known-good BIOS configuration.

## Safety and scope

EC writes can interfere with cooling. Supervise changes, especially under load. Fan 2 starting PWM was tested independently, but not every field is verified: add `--experimental-fan2` to commit changes affecting it. No raw register writes, BIOS mode changes or flash updates. See [register map and bounds](docs/ec-register-map.md).

The tool validates both curves, serializes edits, verifies readback and attempts rollback on failure or interruption. Timed edits restore the original settings at expiry. This is not hardware atomicity: a crash, SIGKILL, failed EC write or power loss can prevent recovery. If restoration fails, stop heavy workloads and check cooling in BIOS. Never run another EC writer alongside this tool. Readback alone does not prove a physical response.

The CLI loads `ec_sys` on demand and unloads it if it was not already present. A preloaded read-only module is left alone and edits are refused. A preloaded writable module stays writable. Stop `monitor` before making changes; an exclusive lock under `/run` protects each session. If `ec0/io` is unavailable, check kernel support, debugfs and kernel lockdown. Do not disable security protections to force access.

## Optional C daemon: `evo-x3-fand`

To reduce rapid fan changes during bursty workloads, try the [experimental smoother](docs/daemon.md). V4.5 requests 2,100 RPM throughout 75–83°C in every power mode. It temporarily lowers both fans' off/start thresholds from 40/50°C to 20/25°C during active cooling and cooldown, sets both slopes to zero, uses calibrated start PWM (15–100) and tachometer feedback to track a shared RPM target, holds extra airflow between bursts and releases it slowly. **Supervise it: a hang or failed restoration can leave cooling low until the firmware override.** Fewer sudden changes can mean more sustained fan noise. It does **not** cap emergency fan speed. Build with `make -C daemon`. Start with `--replay` or read-only `--observe`; only `--control` writes. The Python utility remains standalone.

## Development

`python3 -B -m unittest discover -s tests -v` runs the simulated EC tests without root or hardware. The standalone script contains the CLI, hardware access and curve validation. Check `status` and `--dry-run` on supported hardware; don't use real writes as automated tests.
