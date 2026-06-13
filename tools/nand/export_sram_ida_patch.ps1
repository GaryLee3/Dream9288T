param(
  [string]$Emulator = ".\build-scoop\c33emu.exe",
  [string]$Dump = "D:\workspace\retro\bbk_9288T\K9F2G08U0B-PCB0_20230524_215003.bin",
  [int]$Steps = 25000000,
  [string]$OutJson = "tools\nand\stage\real_nand_sram_00000000_4000.json",
  [string]$OutBin = "tools\nand\stage\real_nand_sram_00000000_4000.bin",
  [string]$OutIdaPy = "tools\nand\stage\patch_sram_00000000.py"
)

$ErrorActionPreference = "Stop"

function Resolve-RepoPath([string]$Path) {
  if ([System.IO.Path]::IsPathRooted($Path)) {
    return $Path
  }
  return Join-Path (Get-Location) $Path
}

function HexByteStringToBytes([object[]]$Bytes) {
  return @($Bytes | ForEach-Object {
      $text = ([string]$_).Trim()
      if (-not $text.StartsWith("0x", [System.StringComparison]::OrdinalIgnoreCase)) {
        throw "expected hex byte string, got '$text'"
      }
      [Convert]::ToByte($text.Substring(2), 16)
    })
}

$resolvedEmulator = Resolve-RepoPath $Emulator
$resolvedDump = Resolve-RepoPath $Dump
$resolvedOutJson = Resolve-RepoPath $OutJson
$resolvedOutBin = Resolve-RepoPath $OutBin
$resolvedOutIdaPy = Resolve-RepoPath $OutIdaPy

if (-not (Test-Path -LiteralPath $resolvedEmulator)) {
  throw "emulator not found: $resolvedEmulator"
}
if (-not (Test-Path -LiteralPath $resolvedDump)) {
  throw "NAND dump not found: $resolvedDump"
}
if ($Steps -le 0) {
  throw "Steps must be positive"
}

New-Item -ItemType Directory -Force -Path (Split-Path -Parent $resolvedOutJson) | Out-Null
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $resolvedOutBin) | Out-Null
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $resolvedOutIdaPy) | Out-Null

$args = @(
  "--steps", [string]$Steps,
  "--max-unknown-accesses", "80",
  "--state-json",
  "--trace-tail", "512",
  "--stop-on-pc", "0x200",
  "--dump-mem", "0x00000000:0x4000",
  "--entry", "0",
  "--load-nand-boot-page", "0", $resolvedDump, "0",
  "--nand-dump", $resolvedDump
)

$stdout = & $resolvedEmulator @args
if ($LASTEXITCODE -ne 0) {
  throw "emulator exited with code $LASTEXITCODE"
}

$jsonText = ($stdout -join "`n")
$state = $jsonText | ConvertFrom-Json
Set-Content -LiteralPath $resolvedOutJson -Value $jsonText -Encoding ASCII

if ([string]$state.pc -ne "0x00000200") {
  throw "SRAM export did not stop at boot1 entry PC=0x00000200; actual $($state.pc)"
}
if ([bool]$state.faulted) {
  throw "SRAM export faulted"
}
if ([int64]$state.suppressed_unknown_accesses -ne 0) {
  throw "SRAM export suppressed unknown accesses: $($state.suppressed_unknown_accesses)"
}
if (@($state.unknown_accesses).Count -ne 0) {
  throw "SRAM export reported unknown accesses"
}

$sramDump = @($state.memory | Where-Object { [string]$_.address -eq "0x00000000" } | Select-Object -First 1)
if ($sramDump.Count -ne 1) {
  throw "SRAM export did not include the 0x00000000 memory dump"
}
$sramBytes = HexByteStringToBytes @($sramDump[0].bytes)
if ($sramBytes.Count -ne 0x4000) {
  throw "SRAM export length mismatch: expected 0x4000, got $($sramBytes.Count)"
}
[IO.File]::WriteAllBytes($resolvedOutBin, [byte[]]$sramBytes)

$script = @'
# IDA Python: patch BBK 9288T/C33 internal SRAM dump at 0x00000000.
# Keep this file next to real_nand_sram_00000000_4000.bin, or edit SRAM_BIN.

import os

import ida_bytes
import ida_kernwin
import ida_name
import ida_segment
import idaapi

SRAM_BASE = 0x00000000
SRAM_SIZE = 0x4000
SRAM_BIN = os.path.join(os.path.dirname(__file__), "real_nand_sram_00000000_4000.bin")


def ensure_sram_segment():
    seg = ida_segment.getseg(SRAM_BASE)
    if seg is not None and seg.start_ea <= SRAM_BASE and seg.end_ea >= SRAM_BASE + SRAM_SIZE:
        return

    if seg is not None:
        ida_segment.del_segm(seg.start_ea, ida_segment.SEGMOD_KILL)

    seg = ida_segment.segment_t()
    seg.start_ea = SRAM_BASE
    seg.end_ea = SRAM_BASE + SRAM_SIZE
    seg.sel = ida_segment.setup_selector(0)
    seg.bitness = 1
    seg.align = ida_segment.saRelByte
    seg.comb = ida_segment.scPub
    seg.perm = ida_segment.SEGPERM_READ | ida_segment.SEGPERM_WRITE | ida_segment.SEGPERM_EXEC
    if not ida_segment.add_segm_ex(seg, "SRAM", "CODE", ida_segment.ADDSEG_OR_DIE):
        raise RuntimeError("failed to create SRAM segment")


def patch_sram():
    if not os.path.exists(SRAM_BIN):
        raise FileNotFoundError(SRAM_BIN)
    with open(SRAM_BIN, "rb") as f:
        data = f.read()
    if len(data) != SRAM_SIZE:
        raise RuntimeError("expected 0x%x bytes, got 0x%x" % (SRAM_SIZE, len(data)))

    ensure_sram_segment()
    ida_bytes.patch_bytes(SRAM_BASE, data)
    ida_name.set_name(SRAM_BASE, "sram_boot0_reset", ida_name.SN_CHECK)
    ida_name.set_name(SRAM_BASE + 0x200, "sram_boot1_entry", ida_name.SN_CHECK)
    idaapi.auto_make_code(SRAM_BASE)
    idaapi.auto_make_code(SRAM_BASE + 0x200)
    idaapi.auto_wait()
    ida_kernwin.msg("Patched 0x%x bytes of SRAM at 0x%08x from %s\n" % (len(data), SRAM_BASE, SRAM_BIN))


patch_sram()
'@

Set-Content -LiteralPath $resolvedOutIdaPy -Value $script -Encoding ASCII

Write-Host ("PASS SRAM IDA export: pc={0} cycles={1} bin={2} ida_py={3}" -f
  $state.pc,
  $state.cycles,
  $resolvedOutBin,
  $resolvedOutIdaPy)
