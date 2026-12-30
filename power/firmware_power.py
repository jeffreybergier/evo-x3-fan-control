#!/usr/bin/python -I
"""Root-installed, host-specific live APU power controls for the EVO-X3."""

import fcntl
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time

DMI = Path('/sys/class/dmi/id')
MODULE = Path('/sys/kernel/ryzen_smu_drv/pm_table')
LOCK = Path('/run/refainery-power-cap.lock')
INITIAL_LIMITS = Path('/run/refainery-power-cap-initial.json')
RYZENADJ = '/usr/local/libexec/refainery-ryzenadj'
FIELDS = (
    ('STAPM LIMIT', 'stapm-limit'),
    ('PPT LIMIT FAST', 'fast-limit'),
    ('PPT LIMIT SLOW', 'slow-limit'),
)
# Silent/Balanced are live caps at GMKtec's published wattages, not BIOS tuples.
# Performance is the tuple verified on refainery after booting that BIOS preset.
PRESETS = {
    'silent': ('Silent', (54000, 54000, 54000)),
    'balanced': ('Balanced', (85000, 85000, 85000)),
    'performance': ('Performance', (115000, 140000, 115000)),
}


def valid_limits(limits):
    return isinstance(limits, (list, tuple)) and len(limits) == len(FIELDS) and all(
        type(value) is int and 0 < value <= 200000 for value in limits
    )


def initial_limits(current):
    """Remember the first observed envelope this boot, before any helper writes."""
    try:
        saved = json.loads(INITIAL_LIMITS.read_text())
    except FileNotFoundError:
        with INITIAL_LIMITS.open('x') as f:
            json.dump(current, f)
        return current
    except ValueError as error:
        raise RuntimeError('Could not read the saved power envelope; no limits changed.') from error
    if not valid_limits(saved):
        raise RuntimeError('Invalid saved power envelope; no limits changed.')
    return tuple(saved)


def within_ceiling(target, ceiling):
    return all(value <= bound for value, bound in zip(target, ceiling))


def run(*command):
    result = subprocess.run(command, capture_output=True, text=True, timeout=5, check=False)
    if result.returncode:
        reason = (result.stderr.strip() or result.stdout.strip()).splitlines()
        raise RuntimeError(f'{Path(command[0]).name}: {reason[0] if reason else "command failed"}')
    return result.stdout


def read_limits():
    text = run(RYZENADJ, '--info')
    if not re.search(r'^PM Table Version: 64020c\s*$', text, re.M | re.I):
        raise RuntimeError('Unsupported SMU power table; no limits changed.')
    limits = []
    for label, _ in FIELDS:
        match = re.search(r'^\|\s*' + label + r'\s*\|\s*(\d{1,3})\.(\d{3})\s*\|', text, re.M)
        if not match:
            raise RuntimeError(f'Could not read {label}.')
        watts, milliwatts = map(int, match.groups())
        limits.append(watts * 1000 + milliwatts)
    if not valid_limits(limits):
        raise RuntimeError('Unexpected SMU power limits; no limits changed.')
    return tuple(limits)


def write_verified(limits):
    run(RYZENADJ, *(f'--{flag}={value}' for (_, flag), value in zip(FIELDS, limits)))
    for _ in range(3):
        time.sleep(0.2)
        actual = read_limits()
        if actual == limits:
            return actual
    raise RuntimeError(f'SMU readback was {actual}, expected {limits} mW.')


def apply_preset(name, original, ceiling):
    label, target = PRESETS[name]
    if not within_ceiling(target, ceiling):
        raise RuntimeError(f'{label} exceeds the limits first read this boot. Select BIOS Performance and reboot to enable higher caps.')
    if target == original:
        return original
    try:
        return write_verified(target)
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        try:
            write_verified(original)
        except (OSError, RuntimeError, subprocess.SubprocessError) as rollback:
            raise RuntimeError(f'Apply failed: {error} Rollback not verified: {rollback} Check the live limits.') from rollback
        raise RuntimeError(f'Apply failed: {error} Previous limits restored.') from error


def snapshot(limits, ceiling):
    return {
        'stapmMw': limits[0], 'fastMw': limits[1], 'slowMw': limits[2],
        'active': next((name for name, (_, values) in PRESETS.items() if values == limits), ''),
        'presets': [{'id': name, 'label': label, 'stapmMw': values[0], 'fastMw': values[1],
                     'available': within_ceiling(values, ceiling)}
                    for name, (label, values) in PRESETS.items()],
    }


def main(args):
    if args != ['status'] and not (len(args) == 2 and args[0] == 'set' and args[1] in PRESETS):
        raise RuntimeError('Usage: refainery-power-cap status | set {silent,balanced,performance}')
    if DMI.joinpath('sys_vendor').read_text().strip() != 'GMKtec' or DMI.joinpath('product_name').read_text().strip() != 'EVO-X3':
        raise RuntimeError('Live caps are supported only on the GMKtec EVO-X3.')
    if DMI.joinpath('bios_version').read_text().strip() != 'EVO-X3_V1.01':
        raise RuntimeError('This EVO-X3 BIOS version has not been validated for live caps.')
    with LOCK.open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        if not MODULE.is_file():
            run('/usr/bin/modprobe', 'ryzen_smu')
        if not MODULE.is_file():
            raise RuntimeError('ryzen_smu did not expose the power table.')
        current = read_limits()
        ceiling = initial_limits(current)
        if args[0] == 'set':
            current = apply_preset(args[1], current, ceiling)
        print(json.dumps(snapshot(current, ceiling)))


if __name__ == '__main__':
    os.umask(0o077)
    try:
        main(sys.argv[1:])
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        print(error, file=sys.stderr)
        sys.exit(1)
