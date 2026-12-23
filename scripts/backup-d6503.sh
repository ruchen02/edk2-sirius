#!/bin/bash
#
# Back up the partitions of a Sony Xperia Z2 (D6503) before flashing this
# firmware. Also collects the device facts the port needs for verification
# (memory layout, device tree, panel).
#
# Reads only - it never writes to the device.
#
#   scripts/backup-d6503.sh --info-only            # metadata only, no root needed
#   scripts/backup-d6503.sh                        # default set (small partitions)
#   scripts/backup-d6503.sh --parts "boot TA ..."  # dump selected partitions
#   scripts/backup-d6503.sh --all                  # every by-name partition
#   scripts/backup-d6503.sh --all --big            # ... including system/userdata
#
# The default set covers everything needed to boot the phone again (boot,
# FOTAKernel, TA, the bootloader chain and configuration partitions). Anything
# larger than 512 MB (system, userdata, cache) is skipped unless --big /
# --big-limit says otherwise.
#
# Requires adb with a root shell: 'adb root' on a userdebug build, or a TWRP
# recovery (whose adb is root). Binary-safe output: run this from bash -
# Git Bash on Windows or WSL - not from PowerShell redirection.
#
set -u

OUT=""
MODE="default"
PARTS="boot FOTAKernel TA LTALabel apps_log fsg modemst1 modemst2 ramdump DDR dbi s1sbl sbl1 rpm tz aboot alt_dbi alt_s1sbl alt_sbl1 alt_rpm alt_tz alt_aboot"
SDCARD_FALLBACK=0
BIG=0
BIG_LIMIT_MB=512

usage() {
  sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'
  exit "${1:-0}"
}

while [ $# -gt 0 ]; do
  case "$1" in
    --out) OUT="${2:?}"; shift 2 ;;
    --info-only) MODE="info"; shift ;;
    --all) MODE="all"; shift ;;
    --parts) PARTS="${2:?}"; shift 2 ;;
    --via-sdcard) SDCARD_FALLBACK=1; shift ;;
    --big) BIG=1; shift ;;
    --big-limit) BIG_LIMIT_MB="${2:?}"; shift 2 ;;
    -h|--help) usage 0 ;;
    *) echo "unknown option: $1" >&2; usage 1 ;;
  esac
done

command -v adb >/dev/null || { echo "adb not found in PATH" >&2; exit 1; }

STAMP="$(date -u +%Y%m%dT%H%M%SZ)"
OUT="${OUT:-device-backup/d6503-$STAMP}"
mkdir -p "$OUT/info"

say() { printf '%s\n' "$*"; }

#
# Locate the device.
#
if ! adb get-state >/dev/null 2>&1; then
  say "No adb device. If the phone is in fastboot mode, capture the bootloader state with:"
  say "  fastboot getvar all            # and save the output"
  say ""
  say "Then boot Android (or a TWRP recovery) and re-run this script with adb available."
  exit 2
fi

say "adb device: $(adb shell getprop ro.product.device 2>/dev/null | tr -d '\r')"
say "output    : $OUT"

#
# Is there already a root shell? Used both for the privileged info below and
# for the partition dump. No side effects here ('adb root' is only requested
# when a dump is actually wanted).
#
ROOT=""
if [ "$(adb shell id -u 2>/dev/null | tr -d '\r')" = "0" ]; then
  ROOT="direct"
elif adb shell 'su -c id' 2>/dev/null | grep -q 'uid=0'; then
  ROOT="su"
fi

#
# Metadata. Everything here is read-only and works without root.
#
capture() {
  local name="$1"; shift
  adb shell "$@" 2>/dev/null | tr -d '\r' > "$OUT/info/$name" || true
  [ -s "$OUT/info/$name" ] || rm -f "$OUT/info/$name"
}

# The memory the boot chain handed over: "memory" is the usable RAM, "reserved"
# what the kernel kept, /proc/iomem names the register blocks and gaps. This is
# what the port's memory map is checked against, so it needs root.
capture_privileged() {
  [ -n "$ROOT" ] || return 0
  capture iomem               cat /proc/iomem
  capture memblock-memory     cat /sys/kernel/debug/memblock/memory
  capture memblock-reserved   cat /sys/kernel/debug/memblock/reserved
  capture soc0                sh -c 'for f in /sys/devices/soc0/*; do printf "%s: " "$f"; cat "$f" 2>/dev/null; echo; done'
  capture fdt-raw             cat /sys/firmware/fdt
  capture interrupts          cat /proc/interrupts
  say "privileged info: iomem, memblock, soc0"
}

say ""
say "--- collecting device info (read-only, no root needed) ---"
capture getprop             getprop
capture cmdline             cat /proc/cmdline
capture partitions          cat /proc/partitions
capture meminfo             cat /proc/meminfo
capture partition-list      ls -l /dev/block/bootdevice/by-name
capture blockdevices        ls -l /dev/block/platform/msm_sdcc.1/by-name
capture block-list          ls -l /dev/block
capture panel               sh -c 'cat /sys/class/graphics/fb0/name /sys/class/graphics/fb0/modes 2>/dev/null'
capture dmesg               dmesg
capture uname               uname -a
capture build-type          getprop ro.build.type
capture build-debuggable    getprop ro.debuggable
capture build-fingerprint   getprop ro.build.fingerprint
capture bootloader          getprop ro.boot.bootloader
capture lk-version          getprop ro.boot.lk_version
capture su-paths            sh -c 'ls -l /system/xbin/su /system/bin/su 2>&1'
capture mounts              cat /proc/mounts
capture_privileged

# Device tree: the memory map and reservations the bootloader handed to the
# kernel. Readable without root when the kernel exposes it, and the evidence
# the port's memory map is checked against.
DT="$(adb shell 'ls -d /proc/device-tree 2>/dev/null || ls -d /sys/firmware/devicetree/base 2>/dev/null' | tr -d '\r' | head -1)"
if [ -n "$DT" ]; then
  capture device-tree tar -cz -C "$DT" .
  [ -f "$OUT/info/device-tree" ] && say "device tree    : $OUT/info/device-tree (from $DT)"
fi

[ -f "$OUT/info/cmdline" ] && { say "kernel cmdline :"; sed 's/^/    /' "$OUT/info/cmdline"; }
[ -f "$OUT/info/build-type" ] && say "build type     : $(cat "$OUT/info/build-type") (debuggable $(cat "$OUT/info/build-debuggable" 2>/dev/null || echo unknown))"

if [ "$MODE" = "info" ]; then
  say ""
  say "Info only (--info-only): nothing was read from the partitions."
  if [ -z "$ROOT" ]; then
    say "Run 'adb root' (userdebug builds) first to also capture the memory map"
    say "(/proc/iomem, memblock) - it needs a root shell."
  fi
  say "For the partition dump you need a root shell - see README.md,"
  say "\"Back up before flashing\" (TWRP in the FOTAKernel slot)."
  exit 0
fi

#
# Root check - the dump needs to be able to read the block devices. A normal
# adb shell cannot: /dev/block/bootdevice is root-only, so "cd" or "dd" there
# fails with "Permission denied" even though the shell is usable.
#
if [ -z "$ROOT" ]; then
  # userdebug builds allow restarting adbd as root
  say ""
  say "no root shell yet - trying 'adb root' (works on userdebug builds only)"
  if adb root >/dev/null 2>&1; then
    adb wait-for-device >/dev/null 2>&1
    sleep 1
    if [ "$(adb shell id -u 2>/dev/null | tr -d '\r')" = "0" ]; then
      ROOT="direct"
      say "adbd restarted as root"
      capture_privileged
    fi
  fi
fi

if [ -z "$ROOT" ]; then
  say ""
  say "No root shell available, so the partitions cannot be read:"
  say "  * /dev/block/* is root-only, which is why 'cd /dev/block/bootdevice'"
  say "    fails as the 'shell' user even on a device where the shell works;"
  say "  * the stock ROM has no 'su' unless it was rooted."
  say ""
  say "Options:"
  say "  1. Flash TWRP into the FOTAKernel (recovery) slot and boot it"
  say "     (power + volume up); TWRP's adb shell is root:"
  say "       fastboot flash FOTAKernel twrp-*-sirius.img"
  say "     then re-run: scripts/backup-d6503.sh --all --out $OUT"
  say "  2. Flash a rooted stock kernel/ramdisk to 'boot' and boot Android."
  say ""
  say "Either way the metadata already collected in $OUT/info is worth keeping -"
  say "in particular info/device-tree (the memory map and reservations) and"
  say "info/partitions (the partition list with sizes)."
  exit 3
fi
say "root      : $ROOT"

RUN() {
  if [ "$ROOT" = "direct" ]; then
    adb shell "$*"
  else
    adb shell "su -c '$*'"
  fi
}

EXECOUT() {
  if [ "$ROOT" = "direct" ]; then
    adb exec-out "$*"
  else
    adb exec-out "su -c '$*'"
  fi
}

BYNAME="$(RUN 'ls -d /dev/block/bootdevice/by-name 2>/dev/null || ls -d /dev/block/platform/msm_sdcc.1/by-name 2>/dev/null' | tr -d '\r' | head -1)"
[ -n "$BYNAME" ] || { echo "could not find the by-name partition directory" >&2; exit 1; }
say "by-name   : $BYNAME"

if [ "$MODE" = "all" ]; then
  PARTS="$(RUN "ls $BYNAME" | tr -d '\r')"
fi

say ""
say "--- dumping partitions ---"
FAILED=0
SKIPPED=""
for p in $PARTS; do
  SIZE="$(RUN "blockdev --getsize64 $BYNAME/$p 2>/dev/null" | tr -d '\r')"
  [ -n "$SIZE" ] || { say "  $p: not present, skipped"; continue; }

  # system/userdata/cache are gigabytes; stream-dumping them over adb takes a
  # long time and is not needed to get the phone booting again. Only dump them
  # when asked for explicitly.
  SIZE_MB=$(( SIZE / 1048576 ))
  if [ "$BIG" != "1" ] && [ "$SIZE_MB" -gt "$BIG_LIMIT_MB" ]; then
    say "  $p: ${SIZE_MB} MB - skipped (over the ${BIG_LIMIT_MB} MB limit, use --big to include)"
    SKIPPED="$SKIPPED $p"
    continue
  fi

  if [ "$SDCARD_FALLBACK" = "1" ]; then
    RUN "dd if=$BYNAME/$p of=/sdcard/$p.img bs=1048576 2>/dev/null" >/dev/null 2>&1
    adb pull "/sdcard/$p.img" "$OUT/$p.img" >/dev/null 2>&1
    RUN "rm -f /sdcard/$p.img" >/dev/null 2>&1
  else
    EXECOUT "dd if=$BYNAME/$p bs=1048576 2>/dev/null" > "$OUT/$p.img"
  fi

  GOT="$(stat -c%s "$OUT/$p.img" 2>/dev/null || echo 0)"
  if [ "$GOT" = "$SIZE" ]; then
    say "  $p: $(numfmt --to=iec "$GOT" 2>/dev/null || echo "$GOT bytes") OK"
  else
    say "  $p: size mismatch (device $SIZE, file $GOT) - check the dump"
    FAILED=1
  fi
done

if [ -n "$SKIPPED" ]; then
  say ""
  say "skipped (large):$SKIPPED"
  say "These hold the stock ROM and personal data. Restoring them is best done from a"
  say "stock FTF; to archive them anyway, re-run with --big (expect tens of minutes"
  say "and several GB), or use 'adb pull' of a mount point instead."
fi

say ""
say "--- checksums and manifest ---"
( cd "$OUT" && sha256sum ./*.img > SHA256SUMS 2>/dev/null )

{
  echo "D6503 backup"
  echo "created   : $STAMP (UTC)"
  echo "device    : $(adb shell getprop ro.product.device 2>/dev/null | tr -d '\r')"
  echo "build     : $(adb shell getprop ro.build.fingerprint 2>/dev/null | tr -d '\r')"
  echo "bootloader: $(adb shell getprop ro.boot.bootloader 2>/dev/null | tr -d '\r')"
  echo "root      : $ROOT"
  echo
  echo "partitions:"
  for f in "$OUT"/*.img; do
    [ -e "$f" ] || continue
    printf '  %-24s %s\n' "$(basename "$f")" "$(stat -c%s "$f")"
  done
  echo
  echo "info files:"
  ls -1 "$OUT/info" | sed 's/^/  /'
} > "$OUT/manifest.txt"

cat > "$OUT/RESTORE.md" <<EOF
# Restoring D6503 partitions

Backup taken $STAMP (UTC).

Only the partitions listed in \`manifest.txt\` are in here; the ones this project
touches can be restored with fastboot while the bootloader is unlocked:

    fastboot flash boot $OUT/boot.img
    fastboot flash FOTAKernel $OUT/FOTAKernel.img

Partitions that fastboot cannot write back (TA, persist, ...) are restored by
writing the image with \`dd\` to the same block device from a root shell:

    adb push $OUT/TA.img /sdcard/
    adb shell su -c 'dd if=/sdcard/TA.img of=/dev/block/bootdevice/by-name/TA bs=1048576'

TA holds the device's DRM/attestation keys - keep it offline, never share it,
and prefer restoring it over re-generating it.

A full stock firmware (FTF for the exact build number, via XperiFirm) is the
safest restore path and also covers every partition this script did not dump.
EOF

say "done: $OUT"
say "restore notes: $OUT/RESTORE.md"
[ "$FAILED" = "0" ] || say "WARNING: at least one partition had a size mismatch - re-check before flashing"
exit 0
