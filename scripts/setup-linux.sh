#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only OR BSD-3-Clause
#
# GV-USB2-Universal — Linux autosetup.
#
# Installs the native GV-USB2 driver (src/linux/gvusb2.c: V4L2 video + ALSA
# audio) through DKMS, so it is rebuilt on every kernel update and loads by
# itself when the stick is plugged in.
#
#   sudo ./scripts/setup-linux.sh             install or update (recommended)
#   ./scripts/setup-linux.sh --check          report only, changes nothing
#   sudo ./scripts/setup-linux.sh --reload    unload and load the driver again
#   sudo ./scripts/setup-linux.sh --uninstall remove the driver and its config
#
# Options:
#   --check       system / driver / device report; no root needed
#   --reload      unload the driver and load it again (after changing options
#                 in /etc/modprobe.d/gvusb2.conf, or if the device misbehaves)
#   --uninstall   remove the DKMS driver, its modprobe config and udev rule
#   --no-deps     do not install packages (you installed them yourself)
#   --userspace   also install the udev rule for the libusb userspace tools
#                 (gvusb2-capture, gvusb2-webcam) and build them
#   -y, --yes     do not ask the package manager for confirmation
#   -h, --help    this text
#
# Full guide: docs/INSTALL-LINUX.md

set -uo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
NAME=gvusb2
VER="$(sed -n 's/^PACKAGE_VERSION="\(.*\)"/\1/p' "$REPO/src/linux/dkms.conf")"
SRC="/usr/src/$NAME-$VER"
KVER="$(uname -r)"
USB_VID=04bb
USB_PID=0532
MODPROBE_CONF=/etc/modprobe.d/gvusb2.conf
UDEV_RULE=/etc/udev/rules.d/99-gvusb2.rules
MOK_DER=/var/lib/shim-signed/mok/MOK.der   # Debian/Ubuntu/Mint DKMS signing key

MODE=install
DEPS=1
USERSPACE=0
YES=0

if [ -t 1 ]; then
    B=$'\e[1m'; G=$'\e[32m'; Y=$'\e[33m'; R=$'\e[31m'; N=$'\e[0m'
else
    B=; G=; Y=; R=; N=
fi
step() { printf '\n%s== %s ==%s\n' "$B" "$*" "$N"; }
ok()   { printf '  %s[ok]%s   %s\n' "$G" "$N" "$*"; }
warn() { printf '  %s[warn]%s %s\n' "$Y" "$N" "$*"; }
bad()  { printf '  %s[fail]%s %s\n' "$R" "$N" "$*"; }
info() { printf '         %s\n' "$*"; }
die()  { printf '\n%sError:%s %s\n' "$R" "$N" "$*" >&2; exit 1; }

usage() { sed -n '4,/^# Full guide/p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; }

for a in "$@"; do
    case "$a" in
        --check)     MODE=check ;;
        --uninstall) MODE=uninstall ;;
        --reload)    MODE=reload ;;
        --no-deps)   DEPS=0 ;;
        --userspace) USERSPACE=1 ;;
        -y|--yes)    YES=1 ;;
        -h|--help)   usage; exit 0 ;;
        *)           usage >&2; die "unknown option: $a" ;;
    esac
done

[ -n "$VER" ] || die "cannot read PACKAGE_VERSION from src/linux/dkms.conf"
if [ "$MODE" != check ] && [ "$(id -u)" != 0 ]; then
    die "run with sudo:  sudo $0 $*"
fi

# ---------------------------------------------------------------- helpers

# sysfs path of the GV-USB2 USB device, or empty
find_usb_dev() {
    local d
    for d in /sys/bus/usb/devices/*; do
        [ -f "$d/idVendor" ] || continue
        if [ "$(cat "$d/idVendor")" = "$USB_VID" ] && \
           [ "$(cat "$d/idProduct")" = "$USB_PID" ]; then
            echo "$d"; return 0
        fi
    done
    return 1
}

# /dev/videoN created by our driver, or empty
find_video_node() {
    local d
    for d in /sys/class/video4linux/video*; do
        [ -f "$d/name" ] || continue
        if [ "$(cat "$d/name")" = "GV-USB2" ] && \
           [ "$(basename "$(readlink -f "$d/device/driver" 2>/dev/null)")" = "$NAME" ]; then
            echo "/dev/$(basename "$d")"; return 0
        fi
    done
    return 1
}

module_loaded() { grep -q "^$NAME " /proc/modules; }

# Who is capturing right now: processes holding the video node open, and a
# running audio capture. The module's use count cannot answer this: the sound
# server (PulseAudio/PipeWire) keeps the card's control device open, and so
# pins the module, for as long as the stick is plugged in.
capture_users() {
    local v pid s
    if v="$(find_video_node)"; then
        find /proc/[0-9]*/fd -maxdepth 1 -lname "$v" 2>/dev/null | cut -d/ -f3 | sort -un |
        while read -r pid; do
            echo "$(cat "/proc/$pid/comm" 2>/dev/null || echo process) (pid $pid) has $v open"
        done
    fi
    for s in /proc/asound/GVUSB2/pcm*c/sub*/status; do
        [ -f "$s" ] || continue
        grep -q '^closed' "$s" || echo "an audio capture from hw:GVUSB2 is running"
    done
}

require_idle() {
    local users
    users="$(capture_users)"
    [ -z "$users" ] && return 0
    printf '%s\n' "$users" | sed 's/^/  /' >&2
    die "the GV-USB2 is capturing. Stop the capture (OBS, ffmpeg, VrecordQt6 preview...), then retry."
}

# Unload the driver. Unbinding the device first makes the kernel drop the sound
# card, so the sound server lets go of it. A plain "modprobe -r" fails with
# "in use" while the stick is plugged in, and cannot remove an insmod-loaded build.
unload_driver() {
    local i n bound=()
    module_loaded || return 0
    for i in "/sys/bus/usb/drivers/$NAME"/*:*; do
        [ -e "$i" ] && bound+=("$(basename "$i")")
    done
    for i in ${bound[@]+"${bound[@]}"}; do
        echo "$i" > "/sys/bus/usb/drivers/$NAME/unbind" 2>/dev/null || true
    done
    for n in $(seq 20); do
        [ "$(cat "/sys/module/$NAME/refcnt" 2>/dev/null || echo 0)" = 0 ] && break
        sleep 0.25
    done
    if rmmod "$NAME" 2>/dev/null; then
        return 0
    fi
    # still pinned: give the device back to the running driver
    for i in ${bound[@]+"${bound[@]}"}; do
        case "$i" in *:1.0) echo "$i" > "/sys/bus/usb/drivers/$NAME/bind" 2>/dev/null || true ;; esac
    done
    return 1
}

# after loading: give the probe (up to ~2 s) time to create the nodes
wait_for_node() {
    local n
    find_usb_dev >/dev/null || return 0
    for n in $(seq 24); do
        find_video_node >/dev/null && return 0
        sleep 0.25
    done
}

deps_present() {
    command -v dkms >/dev/null && command -v make >/dev/null && command -v gcc >/dev/null &&
    command -v v4l2-ctl >/dev/null && command -v arecord >/dev/null &&
    [ -e "/lib/modules/$KVER/build/Makefile" ]
}

# versions of our package known to DKMS; handles both status formats:
#   "gvusb2/0.1.0, 5.15.0-198-generic, x86_64: installed"   (dkms >= 2.8)
#   "gvusb2, 0.1.0, 5.15.0-198-generic, x86_64: installed"  (older)
dkms_versions() {
    command -v dkms >/dev/null || return 0
    dkms status -m "$NAME" 2>/dev/null | sed -En 's/^[^,\/]+[,\/] ?([^,:]+).*/\1/p' | sort -u
}

dkms_installed() {
    command -v dkms >/dev/null && dkms status -m "$NAME" 2>/dev/null | grep -q "installed"
}

secure_boot_on() {
    command -v mokutil >/dev/null && mokutil --sb-state 2>/dev/null | grep -qi "SecureBoot enabled"
}

pkg_manager() {
    local p
    for p in apt-get dnf zypper pacman; do
        command -v "$p" >/dev/null && { echo "$p"; return; }
    done
    echo none
}

# kernel headers package for the RUNNING kernel
headers_pkg() {
    case "$1" in
        apt-get) echo "linux-headers-$KVER" ;;
        dnf)     echo "kernel-devel-$KVER" ;;
        zypper)  # kernel flavour = last field of the release, e.g. -default
                 echo "kernel-${KVER##*-}-devel" ;;
        pacman)  local base=linux
                 [ -f "/usr/lib/modules/$KVER/pkgbase" ] && base="$(cat "/usr/lib/modules/$KVER/pkgbase")"
                 echo "$base-headers" ;;
    esac
}

# ------------------------------------------------------------------ check

report() {
    local usb vnode p speed m users l

    step "System"
    ok "kernel $KVER ($(uname -m))"
    if [ -r /etc/os-release ]; then
        ok "distribution: $(. /etc/os-release; echo "${PRETTY_NAME:-$ID}")"
    fi
    p="$(pkg_manager)"
    [ "$p" = none ] && warn "no supported package manager (apt/dnf/zypper/pacman)" \
                    || ok "package manager: $p"
    if [ -e "/lib/modules/$KVER/build/Makefile" ]; then
        ok "kernel headers present"
    else
        bad "kernel headers missing for $KVER (package: $(headers_pkg "$p"))"
    fi
    command -v dkms >/dev/null && ok "dkms $(dkms --version 2>/dev/null | head -1 | grep -o '[0-9.]*$')" \
                               || bad "dkms not installed"
    if secure_boot_on; then
        warn "Secure Boot is ON: the module must be signed with an enrolled key (see guide)"
    else
        ok "Secure Boot off or not detected"
    fi

    step "Driver"
    if dkms_installed; then
        ok "DKMS: $(dkms status -m "$NAME" | head -1)"
    else
        warn "not installed through DKMS"
    fi
    if module_loaded; then
        ok "module loaded"
        [ -e /sys/module/$NAME/parameters/debug_regs ] && \
            info "auto_std=$(cat /sys/module/$NAME/parameters/auto_std) debug_regs=$(cat /sys/module/$NAME/parameters/debug_regs)"
    else
        warn "module not loaded"
    fi
    for m in gvusb2_video gvusb2_sound; do
        grep -q "^$m " /proc/modules && bad "old reference module $m is loaded (conflicts; installer unloads it)"
    done
    [ -f /etc/modprobe.d/gvusb.conf ] && \
        warn "/etc/modprobe.d/gvusb.conf from the old Isaac-Lozano deploy.sh exists (unused; safe to delete)"

    step "Device"
    if usb="$(find_usb_dev)"; then
        speed="$(cat "$usb/speed" 2>/dev/null)"
        ok "GV-USB2 on USB $(basename "$usb") at ${speed:-?} Mbit/s"
        [ "$speed" = 480 ] || warn "needs a USB 2.0 hi-speed (480 Mbit/s) port; video will not stream"
        if vnode="$(find_video_node)"; then
            ok "video: $vnode"
            for l in /dev/v4l/by-id/*; do
                [ "$(readlink -f "$l" 2>/dev/null)" = "$vnode" ] && info "stable name: $l"
            done
            if command -v v4l2-ctl >/dev/null; then
                v4l2-ctl -d "$vnode" --get-input 2>/dev/null | sed 's/^/         /'
                v4l2-ctl -d "$vnode" --get-standard 2>/dev/null | head -1 | sed 's/^/         /'
                if v4l2-ctl -d "$vnode" --list-inputs 2>/dev/null | grep -q "no signal"; then
                    warn "current input reports NO SIGNAL (check source, cable, input selection)"
                fi
            fi
            [ -r "$vnode" ] && [ -w "$vnode" ] || \
                warn "$vnode not accessible to $(id -un): log out/in, or add yourself to group video"
        else
            warn "no GV-USB2 video node (driver not loaded or not bound; see: sudo dmesg | grep gvusb2)"
        fi
        if [ -d /proc/asound/GVUSB2 ]; then
            ok "audio: ALSA card GVUSB2 (hw:GVUSB2)"
        else
            warn "no ALSA card GVUSB2"
        fi
        users="$(capture_users)"
        [ -n "$users" ] && printf '%s\n' "$users" | sed 's/^/         in use: /'
    else
        warn "GV-USB2 (04bb:0532) not plugged in"
    fi
}

# -------------------------------------------------------------- uninstall

uninstall() {
    step "Removing the gvusb2 driver"
    require_idle
    unload_driver || die "cannot unload the gvusb2 driver (still in use; see: lsmod | grep $NAME)"
    if command -v dkms >/dev/null; then
        local v
        for v in $(dkms_versions); do
            dkms remove -m "$NAME" -v "$v" --all >/dev/null && ok "DKMS $NAME/$v removed"
            rm -rf "/usr/src/$NAME-$v"
        done
    fi
    if [ -f "$MODPROBE_CONF" ]; then
        rm -f "$MODPROBE_CONF" && ok "removed $MODPROBE_CONF"
    fi
    if [ -f "$UDEV_RULE" ]; then
        rm -f "$UDEV_RULE"
        udevadm control --reload-rules 2>/dev/null
        ok "removed $UDEV_RULE"
    fi
    echo
    echo "Done. The GV-USB2 no longer has a driver."
}

# ---------------------------------------------------------------- install

install_deps() {
    local p hdr pkgs=() y=()
    p="$(pkg_manager)"
    hdr="$(headers_pkg "$p")"
    [ "$YES" = 1 ] && y=(-y)
    case "$p" in
        apt-get) pkgs=(dkms build-essential "$hdr" v4l-utils alsa-utils mokutil)
                 apt-get update || warn "apt-get update reported errors; trying to install anyway"
                 apt-get install ${y[@]+"${y[@]}"} "${pkgs[@]}" ;;
        dnf)     pkgs=(dkms gcc make "$hdr" v4l-utils alsa-utils mokutil)
                 dnf install ${y[@]+"${y[@]}"} "${pkgs[@]}" ;;
        zypper)  pkgs=(dkms gcc make "$hdr" v4l-utils alsa-utils mokutil)
                 [ "$YES" = 1 ] && y=(--non-interactive)
                 zypper ${y[@]+"${y[@]}"} install "${pkgs[@]}" ;;
        pacman)  pkgs=(dkms base-devel "$hdr" v4l-utils alsa-utils)
                 [ "$YES" = 1 ] && y=(--noconfirm)
                 pacman -S --needed ${y[@]+"${y[@]}"} "${pkgs[@]}" ;;
        *)       warn "unknown package manager: install dkms, a C compiler, make and kernel headers yourself"
                 return 0 ;;
    esac || die "package installation failed ($p: ${pkgs[*]})"
    ok "packages: ${pkgs[*]}"
}

load_module() {
    local err
    if err="$(modprobe "$NAME" 2>&1)"; then
        ok "module loaded"
        return 0
    fi
    bad "modprobe $NAME failed: $err"
    if echo "$err" | grep -qi "key was rejected\|required key not available" || secure_boot_on; then
        echo
        echo "  Secure Boot blocked the unsigned/unenrolled module. Enrol the DKMS signing key once:"
        if [ -f "$MOK_DER" ]; then
            echo "    sudo mokutil --import $MOK_DER"
        else
            echo "    (find your distribution's DKMS MOK key, e.g. /var/lib/dkms/mok.pub)"
            echo "    sudo mokutil --import /var/lib/dkms/mok.pub"
        fi
        echo "  choose a one-time password, reboot, pick 'Enroll MOK' in the blue screen,"
        echo "  enter the password, then run:  sudo modprobe $NAME"
    fi
    return 1
}

install_driver() {
    local m v vnode loaded_ok=1

    step "1/5 Checks"
    [ -f "$REPO/src/linux/gvusb2.c" ] || die "src/linux/gvusb2.c not found (run from the repository)"
    ok "source: $REPO/src/linux (version $VER)"
    require_idle
    find_usb_dev >/dev/null && ok "GV-USB2 detected" || info "GV-USB2 not plugged in (fine; plug it in afterwards)"

    step "2/5 Dependencies"
    if [ "$DEPS" = 1 ] && deps_present; then
        ok "already installed (dkms, compiler, kernel headers, v4l-utils, alsa-utils)"
    elif [ "$DEPS" = 1 ]; then
        install_deps
    else
        info "skipped (--no-deps)"
    fi
    command -v dkms >/dev/null || die "dkms is not installed"
    [ -e "/lib/modules/$KVER/build/Makefile" ] || \
        die "kernel headers for $KVER are missing (package: $(headers_pkg "$(pkg_manager)")). If you just upgraded the kernel, reboot first."

    step "3/5 Conflicts"
    for m in gvusb2_video gvusb2_sound; do
        if grep -q "^$m " /proc/modules; then
            rmmod "$m" && ok "unloaded old reference module $m" || die "cannot unload $m (close apps using it)"
        fi
    done
    cat > "$MODPROBE_CONF" <<'EOF'
# GV-USB2-Universal (scripts/setup-linux.sh)
# The old Isaac-Lozano modules claim the same device; never autoload them.
blacklist gvusb2_video
blacklist gvusb2_sound
# Driver options (uncomment to change; then: sudo ./scripts/setup-linux.sh --reload)
#options gvusb2 auto_std=0
#options gvusb2 debug_regs=1
EOF
    ok "wrote $MODPROBE_CONF (blacklists the old modules)"
    [ -f /etc/modprobe.d/gvusb.conf ] && \
        warn "/etc/modprobe.d/gvusb.conf (old deploy.sh) exists; unused, safe to delete"

    step "4/5 Build and install (DKMS)"
    for v in $(dkms_versions); do
        dkms remove -m "$NAME" -v "$v" --all >/dev/null && info "removed previous DKMS $NAME/$v"
        rm -rf "/usr/src/$NAME-$v"
    done
    rm -rf "$SRC"; mkdir -p "$SRC"
    cp "$REPO"/src/linux/{gvusb2.c,Kbuild,Makefile,dkms.conf} "$SRC"/
    dkms add -m "$NAME" -v "$VER" >/dev/null || die "dkms add failed"
    if ! dkms build -m "$NAME" -v "$VER"; then
        die "build failed; see /var/lib/dkms/$NAME/$VER/build/make.log"
    fi
    # the old driver keeps running until the new one has built
    unload_driver || die "cannot unload the running gvusb2 driver (still in use; see: lsmod | grep $NAME)"
    dkms install -m "$NAME" -v "$VER" >/dev/null || die "dkms install failed"
    ok "installed $NAME $VER for $KVER (rebuilt automatically on kernel updates)"
    load_module || loaded_ok=0

    if [ "$USERSPACE" = 1 ]; then
        step "Userspace tools (--userspace)"
        install -m 0644 "$REPO/packaging/udev/99-gvusb2.rules" "$UDEV_RULE"
        udevadm control --reload-rules
        ok "udev rule $UDEV_RULE (plugdev + uaccess)"
        if [ -n "${SUDO_USER:-}" ] && getent group plugdev >/dev/null && \
           ! id -nG "$SUDO_USER" | grep -qw plugdev; then
            usermod -aG plugdev "$SUDO_USER" && ok "added $SUDO_USER to plugdev (log out/in)"
        fi
        if command -v pkg-config >/dev/null && pkg-config --exists libusb-1.0; then
            if [ -n "${SUDO_USER:-}" ]; then
                sudo -u "$SUDO_USER" make -C "$REPO" >/dev/null && ok "built userspace tools in $REPO"
            else
                make -C "$REPO" >/dev/null && ok "built userspace tools in $REPO"
            fi
        else
            warn "libusb-1.0 development files missing; install libusb-1.0-0-dev (or libusb1-devel) and run make"
        fi
        info "note: while the kernel driver owns the stick, the userspace tools cannot open it"
    fi

    step "5/5 Verify"
    [ "$loaded_ok" = 1 ] && wait_for_node
    report

    echo
    if [ "$loaded_ok" = 1 ]; then
        printf '%sDone.%s The driver loads by itself whenever the GV-USB2 is plugged in.\n' "$G" "$N"
        if vnode="$(find_video_node)"; then
            echo "Quick test:  ffplay -f v4l2 -i $vnode      (audio: ffplay -f alsa -i hw:GVUSB2)"
        else
            echo "Plug in the GV-USB2, then check:  ./scripts/setup-linux.sh --check"
        fi
        echo "Guide:       docs/INSTALL-LINUX.md"
    else
        printf '%sInstalled, but not loaded yet%s: follow the Secure Boot steps above.\n' "$Y" "$N"
        exit 2
    fi
}

reload_driver() {
    step "Reloading the gvusb2 driver"
    require_idle
    if module_loaded; then
        unload_driver || die "cannot unload the gvusb2 driver (still in use; see: lsmod | grep $NAME)"
        ok "unloaded"
    fi
    if modinfo "$NAME" >/dev/null 2>&1; then
        load_module || exit 2
    elif [ -f "$REPO/src/linux/$NAME.ko" ]; then
        insmod "$REPO/src/linux/$NAME.ko" || die "insmod failed (see: sudo dmesg | tail)"
        ok "loaded the development build src/linux/$NAME.ko (not installed: gone after a reboot)"
    else
        die "the driver is not installed. Install it with: sudo $0"
    fi
    wait_for_node
    report
}

case "$MODE" in
    check)     report ;;
    reload)    reload_driver ;;
    uninstall) uninstall ;;
    install)   install_driver ;;
esac
