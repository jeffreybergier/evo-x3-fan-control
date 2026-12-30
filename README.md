# evo-x3-fan-control

> [!CAUTION]
> ## Entirely vibe coded with Astra 6.3
>
> **No human has reviewed the code or this README.** This tool runs as root and can change how your computer cools itself. Use at your own risk.

Linux cooling and power tools tested on one **GMKtec EVO-X3, BIOS `EVO-X3_V1.01`**. Experimental, not vendor-supported. Choose only the parts you need:

| Goal | Tool | Requirements |
| --- | --- | --- |
| Inspect, back up or edit fan curves | [Standalone CLI](#fan-cli) | Python 3.9+ standard library |
| Smooth rapid fan speed changes | [V4.5 daemon and systemd service](docs/daemon.md) | C compiler, Linux pidfds; service also uses the CLI and Python |
| Select a live APU power cap | [Optional power helper](#optional-apu-power-control) | Python, RyzenAdj and `ryzen_smu` |

Live fan access requires root, `modprobe`, kernel `ec_sys` and mounted debugfs. Select **Manual PWM Mode** in BIOS before editing. The firmware still controls speed; this is not a fixed-RPM controller. Neither fan tool changes APU power limits.

## Fan CLI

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

For the tested setup, set **both** BIOS curves to off/start/full **40/50/90°C**, start PWM **15**, slope **1**. See [installation, supervised start, shutdown and recovery](docs/daemon.md#systemd-service). The service stops before normal systemd sleep, does not restart automatically and has a separate recovery process. Do not rely on it as a hardware failsafe.

During two three-minute Performance runs at approximately 60% CPU, Fan 1 made 40 changes of at least 500 RPM between samples under BIOS control versus zero with V4.5 after startup. Peak CPU temperatures were **97.75°C and 98°C** respectively. These are individual runs with different starting temperatures, not proof of thermal equivalence, throttling or lower sound pressure.

## Optional APU power control

Our helper wraps [FlyGoat/RyzenAdj](https://github.com/FlyGoat/RyzenAdj) and uses the [CkNoSFeRaTU Strix Halo fork of `ryzen_smu`](https://github.com/CkNoSFeRaTU/ryzen_smu). We built both from source, not an AUR package. The [power guide](power/README.md) lists exact commits, Arch prerequisites, installation, limitations and removal. The build script fetches missing checkouts with `gh` and builds pinned revisions. Run as a regular user:

```sh
bash power/build-firmware-power.sh --check   # build only
# After reviewing the sources and the DKMS installation steps:
bash power/build-firmware-power.sh --install
sudo /usr/local/libexec/refainery-power-cap status
sudo /usr/local/libexec/refainery-power-cap set balanced
```

Choose `silent` (54 W), `balanced` (85 W) or `performance` (115 W sustained, 140 W fast). These are live limits, **not** BIOS mode changes. The first status or set call records this boot's observed ceilings. The helper refuses higher presets. It works without the daemon; the daemon uses the same curve at every power level.

## Development

`make -C daemon test` and `python3 -B -m unittest discover -s tests -v` run policy, recovery, service and power tests without root or hardware. The standalone script contains the CLI, hardware access and curve validation. Check `status` and `--dry-run` on supported hardware; don't use real writes as automated tests.
