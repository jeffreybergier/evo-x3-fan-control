#!/usr/bin/bash
# Rebuild the EVO-X3 power backend without installing anything by default.
set -euo pipefail

HERE=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
readonly HERE
readonly RYZENADJ_COMMIT=44438e1ba2bd5882b7ce68b6d2cfae9599fcf2b8
readonly SMU_COMMIT=2ffbd7b9de10ee86186f9c2c479d245b9b7334d6
readonly SMU_VERSION=0.1.7
KERNEL=$(uname -r)
readonly KERNEL
readonly SOURCES="$HOME/Developer"
readonly DKMS_SOURCE="/usr/src/ryzen_smu-$SMU_VERSION"
readonly -a SMU_FILES=(Makefile dkms.conf drv.c smu.c smu.h lib/smu_common.c lib/smu_common.h)

fail() { printf '%s\n' "$*" >&2; exit 1; }

case "${1:---check}" in
    --check|--install) action=${1:---check}; [[ $# -le 1 ]] || fail 'Usage: build-firmware-power.sh [--check|--install]' ;;
    *) fail 'Usage: build-firmware-power.sh [--check|--install]' ;;
esac
(( EUID != 0 )) || fail 'Run this script as your regular user; --install uses sudo for system files.'
[[ -r "/usr/lib/modules/$KERNEL/build/Makefile" ]] || fail "Missing headers for the running kernel ($KERNEL)."
if [[ $action == --install ]]; then
    [[ $(< /sys/class/dmi/id/sys_vendor) == GMKtec && $(< /sys/class/dmi/id/product_name) == EVO-X3 \
        && $(< /sys/class/dmi/id/bios_version) == EVO-X3_V1.01 ]] \
        || fail 'Installation is only validated on the GMKtec EVO-X3 with BIOS EVO-X3_V1.01.'
fi

work=$(mktemp -d "${TMPDIR:-/tmp}/refainery-firmware-build.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

extract_pin() {
    local upstream=$1 checkout=$2 pin=$3 destination=$4
    if [[ ! -e $checkout ]]; then
        mkdir -p -- "$SOURCES"
        gh repo clone "$upstream" "$checkout"
    fi
    git -C "$checkout" cat-file -e "$pin^{commit}" 2>/dev/null \
        || fail "Missing $pin in $checkout; fetch the pinned revision from $upstream and rerun."
    mkdir -- "$destination"
    git -C "$checkout" archive "$pin" | tar -x -C "$destination"
}

extract_pin FlyGoat/RyzenAdj "$SOURCES/RyzenAdj" "$RYZENADJ_COMMIT" "$work/ryzenadj"
extract_pin CkNoSFeRaTU/ryzen_smu "$SOURCES/ryzen_smu" "$SMU_COMMIT" "$work/ryzen_smu"
cmake -S "$work/ryzenadj" -B "$work/build" -DCMAKE_BUILD_TYPE=Release
cmake --build "$work/build" --parallel 4

if [[ $action == --check ]]; then
    make -C "/usr/lib/modules/$KERNEL/build" M="$work/ryzen_smu" -j4 modules
    modinfo -F vermagic "$work/ryzen_smu/ryzen_smu.ko"
    printf 'Both pinned dependencies built. No system files installed.\n'
    exit 0
fi

# Match the pinned upstream DKMS installer, but copy only its inputs and do not
# run make as root with a user-owned Makefile. Never replace different sources.
config=$(< "$work/ryzen_smu/dkms.conf")
config=${config//@CFLGS@/}
printf '%s\n' "${config//@VERSION@/$SMU_VERSION}" > "$work/ryzen_smu/dkms.conf"
if [[ -e $DKMS_SOURCE || -L $DKMS_SOURCE ]]; then
    for file in "${SMU_FILES[@]}"; do
        cmp -s -- "$work/ryzen_smu/$file" "$DKMS_SOURCE/$file" \
            || fail "Existing DKMS source differs ($DKMS_SOURCE/$file); not replacing it."
    done
fi
if [[ ! -d $DKMS_SOURCE ]]; then
    sudo install -d -o root -g root -m 0755 -- "$DKMS_SOURCE" "$DKMS_SOURCE/lib"
    for file in "${SMU_FILES[@]}"; do
        sudo install -o root -g root -m 0644 -- "$work/ryzen_smu/$file" "$DKMS_SOURCE/$file"
    done
fi
if [[ -z $(dkms status "ryzen_smu/$SMU_VERSION") ]]; then
    sudo dkms add "ryzen_smu/$SMU_VERSION"
fi
if [[ $(dkms status "ryzen_smu/$SMU_VERSION" -k "$KERNEL") != *': installed'* ]]; then
    sudo dkms install "ryzen_smu/$SMU_VERSION" -k "$KERNEL"
fi
sudo install -d -o root -g root -m 0755 -- /usr/local/libexec
sudo install -o root -g root -m 0755 -- "$work/build/ryzenadj" /usr/local/libexec/refainery-ryzenadj
sudo install -o root -g root -m 0755 -- "$HERE/firmware_power.py" /usr/local/libexec/refainery-power-cap
printf 'Installed. Inspect live caps with: sudo -n /usr/local/libexec/refainery-power-cap status\n'
