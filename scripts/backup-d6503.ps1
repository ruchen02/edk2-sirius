<#
.SYNOPSIS
  Back up the partitions of a Sony Xperia Z2 (D6503) before flashing, and
  collect the device facts the port needs for verification.

.DESCRIPTION
  PowerShell port of scripts/backup-d6503.sh for Windows systems that have
  adb but no bash (Git Bash/WSL). Reads only - it never writes to the device.

  Two stages:
    1. metadata (no root, no writes): kernel cmdline, partition list, panel,
       build/bootloader strings and a tarball of /proc/device-tree - the
       evidence the port's memory map is checked against;
    2. partition images, once adb has a root shell (adb root on userdebug
       builds, or TWRP whose adb is root).

  Binary safety: adb output is streamed straight into files through a process
  pipe, never through PowerShell redirection.

.EXAMPLE
  .\scripts\backup-d6503.ps1 -InfoOnly -Out device-backup\info
  adb root
  .\scripts\backup-d6503.ps1 -Out device-backup\full
  .\scripts\backup-d6503.ps1 -All -Big -Out device-backup\all
#>
[CmdletBinding()]
param(
  [string]$Out = "",
  [switch]$InfoOnly,
  [switch]$All,
  [string[]]$Parts = @(
    "boot", "FOTAKernel", "TA", "LTALabel", "apps_log", "fsg", "modemst1",
    "modemst2", "ramdump", "DDR", "dbi", "s1sbl", "sbl1", "rpm", "tz",
    "aboot", "alt_dbi", "alt_s1sbl", "alt_sbl1", "alt_rpm", "alt_tz",
    "alt_aboot"
  ),
  [switch]$Big,
  [int]$BigLimitMB = 512,
  [switch]$ViaSdcard
)

$ErrorActionPreference = "Stop"

function Write-Step($text) { Write-Host $text }

function Invoke-AdbText {
  param([string[]]$AdbArgs)
  $out = & adb @AdbArgs 2>$null
  # adb output arrives as one string or an array of lines, sometimes with a
  # trailing empty element; normalise it and trim, because callers compare
  # against exact strings ("0", "device", a size in bytes).
  $text = [string]::Join("`n", @($out))
  $text = $text -replace "`r", ""
  return $text.Trim()
}

function Save-AdbStream {
  # Runs "adb <args>" and streams stdout straight into $Path (binary safe).
  param([string[]]$AdbArgs, [string]$Path)
  $psi = New-Object System.Diagnostics.ProcessStartInfo
  $psi.FileName = "adb"
  $psi.Arguments = ($AdbArgs | ForEach-Object {
      if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ }
    }) -join " "
  $psi.UseShellExecute = $false
  $psi.RedirectStandardOutput = $true
  $psi.RedirectStandardError = $true
  $proc = [System.Diagnostics.Process]::Start($psi)
  try {
    $fs = [System.IO.File]::Create($Path)
    try { $proc.StandardOutput.BaseStream.CopyTo($fs) } finally { $fs.Dispose() }
    $proc.StandardError.ReadToEnd() | Out-Null
    $proc.WaitForExit()
  } finally {
    if (-not $proc.HasExited) { $proc.Kill() }
  }
  return (Get-Item -LiteralPath $Path).Length
}

function Save-Info {
  param([string]$Name, [string]$Command)
  # $Command is evaluated by the device's shell.
  $dest = Join-Path $script:InfoDir $Name
  $len = Save-AdbStream -AdbArgs @("shell", $Command) -Path $dest
  if ($len -eq 0) { Remove-Item -LiteralPath $dest -Force }
}

function Save-PrivilegedInfo {
  # The memory the boot chain handed over: "memory" is the usable RAM,
  # "reserved" what the kernel kept, /proc/iomem names the register blocks and
  # the gaps. This is what the port's memory map is checked against, so it
  # needs a root shell.
  if (-not $script:Root) { return }
  Save-Info "iomem"             "cat /proc/iomem"
  Save-Info "memblock-memory"   "cat /sys/kernel/debug/memblock/memory"
  Save-Info "memblock-reserved" "cat /sys/kernel/debug/memblock/reserved"
  Save-Info "soc0"              "ls /sys/devices/soc0; cat /sys/devices/soc0/machine /sys/devices/soc0/family /sys/devices/soc0/soc_id /sys/devices/soc0/revision /sys/devices/soc0/platform_version /sys/devices/soc0/build_id"
  Save-Info "fdt-raw"           "cat /sys/firmware/fdt"
  Save-Info "interrupts"        "cat /proc/interrupts"
  Write-Step "privileged info: iomem, memblock, soc0"
}

if (-not (Get-Command adb -ErrorAction SilentlyContinue)) { throw "adb not found in PATH" }

$stamp = (Get-Date).ToUniversalTime().ToString("yyyyMMddTHHmmssZ")
if (-not $Out) { $Out = Join-Path "device-backup" "d6503-$stamp" }
$Out = [System.IO.Path]::GetFullPath($Out)
$script:InfoDir = Join-Path $Out "info"
New-Item -ItemType Directory -Force -Path $script:InfoDir | Out-Null

$device = Invoke-AdbText @("get-state")
if ($device -ne "device") {
  Write-Step "No adb device in 'device' state (got '$device')."
  Write-Step "If the phone is in fastboot mode, save 'fastboot getvar all' first,"
  Write-Step "then boot Android (or TWRP) and re-run this script."
  exit 2
}

$product = Invoke-AdbText @("shell", "getprop ro.product.device")
Write-Step "adb device: $product"
Write-Step "output    : $Out"

#
# Is there already a root shell? Used for the privileged info below and for
# the partition dump. No side effects here - 'adb root' is only requested when
# a dump is actually wanted.
#
$script:Root = ""
if ((Invoke-AdbText @("shell", "id -u")) -eq "0") { $script:Root = "direct" }

Write-Step ""
Write-Step "--- collecting device info (read-only, no root needed) ---"
Save-Info "getprop"           "getprop"
Save-Info "cmdline"           "cat /proc/cmdline"
Save-Info "partitions"        "cat /proc/partitions"
Save-Info "meminfo"           "cat /proc/meminfo"
Save-Info "partition-list"    "ls -l /dev/block/bootdevice/by-name"
Save-Info "blockdevices"      "ls -l /dev/block/platform/msm_sdcc.1/by-name"
Save-Info "block-list"        "ls -l /dev/block"
Save-Info "panel"             "cat /sys/class/graphics/fb0/name /sys/class/graphics/fb0/modes"
Save-Info "dmesg"             "dmesg"
Save-Info "uname"             "uname -a"
Save-Info "build-type"        "getprop ro.build.type"
Save-Info "build-debuggable"  "getprop ro.debuggable"
Save-Info "build-fingerprint" "getprop ro.build.fingerprint"
Save-Info "bootloader"        "getprop ro.boot.bootloader"
Save-Info "lk-version"        "getprop ro.boot.lk_version"
Save-Info "su-paths"          "ls -l /system/xbin/su /system/bin/su"
Save-Info "mounts"            "cat /proc/mounts"
Save-PrivilegedInfo

$dt = [string](Invoke-AdbText @("shell", "ls -d /proc/device-tree 2>/dev/null || ls -d /sys/firmware/devicetree/base 2>/dev/null"))
if ($dt) {
  $dt = $dt.Split("`n")[0].Trim()
  $len = Save-AdbStream -AdbArgs @("shell", "tar -cz -C $dt .") -Path (Join-Path $script:InfoDir "device-tree.tar.gz")
  if ($len -gt 0) { Write-Step "device tree    : info\device-tree.tar.gz (from $dt, $len bytes)" }
  else { Remove-Item -LiteralPath (Join-Path $script:InfoDir "device-tree.tar.gz") -Force }
}

$cmdline = Join-Path $script:InfoDir "cmdline"
if (Test-Path -LiteralPath $cmdline) {
  Write-Step "kernel cmdline :"
  Get-Content -LiteralPath $cmdline | ForEach-Object { Write-Step "    $_" }
}
if (Test-Path -LiteralPath (Join-Path $script:InfoDir "build-type")) {
  Write-Step ("build type     : " + (Get-Content -LiteralPath (Join-Path $script:InfoDir "build-type")))
}

if ($InfoOnly) {
  Write-Step ""
  Write-Step "Info only (-InfoOnly): nothing was read from the partitions."
  if (-not $script:Root) {
    Write-Step "Run 'adb root' (userdebug builds) first to also capture the memory map"
    Write-Step "(/proc/iomem, memblock) - it needs a root shell."
  }
  Write-Step "For the partition dump you need a root shell - 'adb root' on a userdebug"
  Write-Step "build, or TWRP in the FOTAKernel slot."
  exit 0
}

#
# Root check.
#
$root = $script:Root
if (-not $root) {
  Write-Step ""
  Write-Step "no root shell yet - trying 'adb root' (userdebug builds only)"
  & adb root 2>$null | Out-Null
  if ($LASTEXITCODE -eq 0) {
    & adb wait-for-device | Out-Null
    Start-Sleep -Seconds 1
    if ((Invoke-AdbText @("shell", "id -u")) -eq "0") {
      $root = "direct"
      $script:Root = "direct"
      Write-Step "adbd restarted as root"
      Save-PrivilegedInfo
    }
  }
}
if (-not $root) {
  Write-Step ""
  Write-Step "No root shell available, so the partitions cannot be read:"
  Write-Step "  /dev/block is root-only, and stock ROMs have no su."
  Write-Step "Options:"
  Write-Step "  1. adb root     (userdebug/eng builds - check getprop ro.build.type)"
  Write-Step "  2. TWRP in the recovery slot: fastboot flash FOTAKernel twrp-*-sirius.img"
  Write-Step "     boot it (power + volume up), then re-run this script."
  Write-Step ""
  Write-Step "The metadata in $script:InfoDir is still worth keeping."
  exit 3
}

$byName = [string](Invoke-AdbText @("shell", "ls -d /dev/block/bootdevice/by-name 2>/dev/null || ls -d /dev/block/platform/msm_sdcc.1/by-name 2>/dev/null"))
if (-not $byName) { throw "could not find the by-name partition directory" }
$byName = $byName.Split("`n")[0].Trim()
if (-not $byName) { throw "could not find the by-name partition directory" }
Write-Step "root      : $root"
Write-Step "by-name   : $byName"

if ($All) {
  $Parts = (Invoke-AdbText @("shell", "ls $byName")) -split "\s+" | Where-Object { $_ }
}

Write-Step ""
Write-Step "--- dumping partitions ---"
$failed = $false
$skipped = @()
foreach ($p in $Parts) {
  $sizeText = Invoke-AdbText @("shell", "blockdev --getsize64 $byName/$p")
  if (-not $sizeText -or $sizeText -notmatch '^\d+$' -or [int64]$sizeText -eq 0) {
    Write-Step "  ${p}: not present, skipped"
    continue
  }
  [int64]$size = $sizeText
  $sizeMB = [math]::Floor($size / 1MB)

  if (-not $Big -and $sizeMB -gt $BigLimitMB) {
    Write-Step "  ${p}: $sizeMB MB - skipped (over the $BigLimitMB MB limit, use -Big to include)"
    $skipped += $p
    continue
  }

  $dest = Join-Path $Out "$p.img"
  if ($ViaSdcard) {
    & adb shell "dd if=$byName/$p of=/sdcard/$p.img bs=1048576 2>/dev/null" 2>$null | Out-Null
    & adb pull "/sdcard/$p.img" $dest 2>$null | Out-Null
    & adb shell "rm -f /sdcard/$p.img" 2>$null | Out-Null
  } else {
    Save-AdbStream -AdbArgs @("exec-out", "dd if=$byName/$p bs=1048576 2>/dev/null") -Path $dest | Out-Null
  }

  [int64]$got = (Get-Item -LiteralPath $dest).Length
  if ($got -eq $size) {
    Write-Step ("  ${p}: {0:N1} MB OK" -f ($got / 1MB))
  } else {
    Write-Step "  ${p}: SIZE MISMATCH (device $size, file $got) - check the dump"
    $failed = $true
  }
}

if ($skipped.Count -gt 0) {
  Write-Step ""
  Write-Step ("skipped (large): " + ($skipped -join " "))
  Write-Step "These hold the stock ROM and personal data; restoring them is best done"
  Write-Step "from a stock FTF. Use -Big to archive them anyway (tens of minutes, GBs)."
}

Write-Step ""
Write-Step "--- checksums and manifest ---"
$lines = @()
foreach ($f in Get-ChildItem -LiteralPath $Out -Filter *.img | Sort-Object Name) {
  $hash = (Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash.ToLower()
  $lines += "$hash  ./$($f.Name)"
}
$lines | Set-Content -LiteralPath (Join-Path $Out "SHA256SUMS") -Encoding ascii

$manifest = @()
$manifest += "D6503 backup"
$manifest += "created   : $stamp (UTC)"
$manifest += "device    : $(Invoke-AdbText @('shell','getprop ro.product.device'))"
$manifest += "build     : $(Invoke-AdbText @('shell','getprop ro.build.fingerprint'))"
$manifest += "bootloader: $(Invoke-AdbText @('shell','getprop ro.boot.bootloader'))"
$manifest += "root      : $root"
$manifest += ""
$manifest += "partitions:"
foreach ($f in Get-ChildItem -LiteralPath $Out -Filter *.img | Sort-Object Name) {
  $manifest += ("  {0,-24} {1}" -f $f.Name, $f.Length)
}
$manifest += ""
$manifest += "info files:"
$manifest += (Get-ChildItem -LiteralPath $script:InfoDir | ForEach-Object { "  $($_.Name)" })
$manifest | Set-Content -LiteralPath (Join-Path $Out "manifest.txt") -Encoding ascii

$restore = @"
# Restoring D6503 partitions

Backup taken $stamp (UTC).

Partitions fastboot can write back (bootloader unlocked):

    fastboot flash boot $Out\boot.img
    fastboot flash FOTAKernel $Out\FOTAKernel.img

Everything else (TA, LTALabel, fsg, modemst, ...) has to be written with dd
from a root shell:

    adb push $Out\TA.img /sdcard/
    adb shell su -c 'dd if=/sdcard/TA.img of=/dev/block/bootdevice/by-name/TA bs=1048576'

TA holds the device's DRM/attestation keys - keep it offline, never share it,
and prefer restoring it over regenerating it.

A full stock firmware (FTF for the exact build number, via XperiFirm) is the
safest restore path and also covers every partition this script did not dump.
"@
$restore | Set-Content -LiteralPath (Join-Path $Out "RESTORE.md") -Encoding ascii

Write-Step "done: $Out"
Write-Step "restore notes: $(Join-Path $Out 'RESTORE.md')"
if ($failed) {
  Write-Step "WARNING: at least one partition had a size mismatch - re-check before flashing"
  exit 1
}
exit 0
