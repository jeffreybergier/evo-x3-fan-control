# Optional live APU power caps

`firmware_power.py` is a small Python wrapper around RyzenAdj. It is independent of the fan CLI and daemon. Changing a power cap does **not** switch BIOS presets or fan curves. Neither fan tool needs RyzenAdj or an out-of-tree kernel module.

## Where the tools come from

These are the exact sources built on our Arch Linux EVO-X3, not pacman or AUR packages:

* [FlyGoat/RyzenAdj at 44438e1](https://github.com/FlyGoat/RyzenAdj/tree/44438e1ba2bd5882b7ce68b6d2cfae9599fcf2b8) — reads and sets AMD SMU limits.
* [CkNoSFeRaTU/ryzen_smu at 2ffbd7b](https://github.com/CkNoSFeRaTU/ryzen_smu/tree/2ffbd7b9de10ee86186f9c2c479d245b9b7334d6) — the Strix Halo capable kernel driver fork, registered as `ryzen_smu/0.1.7` with DKMS.

Review both upstreams and [the installer](build-firmware-power.sh) before installing kernel code. Pins reproduce our source selection, not a guarantee of compatibility with future kernels or firmware. Do not disable kernel security protections to make this work.

## Build and install on Arch Linux

Prerequisites: Git, authenticated GitHub CLI (`gh`) for missing clones, CMake, a C/C++ toolchain, `pciutils`, Python 3 (`/usr/bin/python`), and headers matching `uname -r`. Installation also needs DKMS and sudo. For example, on the standard Arch `linux` kernel (substitute your kernel's headers as appropriate):

```sh
sudo pacman -S --needed base-devel git github-cli cmake pciutils python dkms linux-headers
```

From the repository root **as your normal user**:

```sh
bash power/build-firmware-power.sh --check
# Optional, separate administrator step after reviewing the build:
bash power/build-firmware-power.sh --install
sudo /usr/local/libexec/refainery-power-cap status
```

The script clones missing checkouts to `~/Developer/RyzenAdj` and `~/Developer/ryzen_smu` and exports the pinned commits to a temporary directory without changing existing working trees. If a pin is missing, fetch it from the named upstream first. `--check` builds both without installing them. `--install` installs root-owned `refainery-ryzenadj` and `refainery-power-cap` under `/usr/local/libexec` and registers the module. It refuses different DKMS sources under the same version. DKMS needs matching headers for kernel upgrades. The helper loads `ryzen_smu` on demand, including for status. No modules-load entry, sudoers changes, GUI or timer are required. The historical `refainery-` names preserve existing desktop integrations.

## Use

The helper checks the GMKtec EVO-X3, BIOS `EVO-X3_V1.01` and SMU table `64020c`. `status` returns JSON with the live values in **milliwatts**, the matching preset (empty if custom), and availability. Choose one preset, for example:

```sh
sudo /usr/local/libexec/refainery-power-cap set balanced
sudo /usr/local/libexec/refainery-power-cap status
```

| Argument to `set` | STAPM | Fast PPT | Slow PPT |
| --- | ---: | ---: | ---: |
| `silent` | 54 W | 54 W | 54 W |
| `balanced` | 85 W | 85 W | 85 W |
| `performance` | 115 W | 140 W | 115 W |

Silent and Balanced are our live caps, not verified BIOS tuples. Performance matched our boot-time limits in BIOS Performance. It can drive the CPU to the observed 98°C thermal limit even at full fan speed. The helper does not change temperature limits, the separate APU PPT limit or UEFI settings. It does not schedule or persist changes across reboots.

The **first invocation**, even `status`, saves the observed limits in `/run/refainery-power-cap-initial.json`. This is not a direct reading of BIOS settings. Run before any other power utility, and do not run competing writers. Each target must fit all three saved ceilings. If a preset is unavailable, check the BIOS selection and reboot rather than editing or deleting the saved file. Changes are serialized, read back and rolled back on detected write errors. Rollback can fail or be interrupted. If limits are uncertain, stop heavy work, recheck status and reboot to restore firmware defaults.

## Removal

Stop any external scheduler or panel using these commands. Restore the intended limits before removing the helper or reboot afterwards. Remove only the two named files under `/usr/local/libexec`. If no other tool needs this module and this installer owns it, unload it with `sudo modprobe -r ryzen_smu`, remove the registration with `sudo dkms remove ryzen_smu/0.1.7 --all`, then remove only the matching source directory `/usr/src/ryzen_smu-0.1.7`. Do not remove a shared installation. The fan service is independent.
