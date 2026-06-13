param(
  [string]$Emulator = ".\build-scoop\c33emu.exe",
  [string]$Dump = "D:\workspace\retro\bbk_9288T\K9F2G08U0B-PCB0_20230524_215003.bin",
  [int]$Steps = 100000000,
  [string]$OutJson = "tools\nand\stage\real_nand_deadloop_sram.json",
  [string]$OutBin = "tools\nand\stage\real_nand_deadloop_sram_00000000_4000.bin",
  [string]$OutIdc = "tools\nand\stage\patch_deadloop_sram_00000000.idc"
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
$resolvedOutIdc = Resolve-RepoPath $OutIdc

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
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $resolvedOutIdc) | Out-Null

$args = @(
  "--steps", [string]$Steps,
  "--max-unknown-accesses", "80",
  "--state-json",
  "--trace-tail", "64",
  "--dump-mem", "0x00000000:0x4000",
  "--dump-mem", "0x01ffffc0:0x40",
  "--dump-mem", "0x003a0200:0x12",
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

if ([string]$state.pc -ne "0x00000058") {
  throw "dead-loop SRAM export did not end at PC=0x00000058; actual $($state.pc)"
}
if (-not [bool]$state.halted) {
  throw "dead-loop SRAM export did not halt"
}
if ([bool]$state.faulted) {
  throw "dead-loop SRAM export faulted"
}
if ([int64]$state.suppressed_unknown_accesses -ne 0) {
  throw "dead-loop SRAM export suppressed unknown accesses: $($state.suppressed_unknown_accesses)"
}
if (@($state.unknown_accesses).Count -ne 0) {
  throw "dead-loop SRAM export reported unknown accesses"
}

$sramDump = @($state.memory | Where-Object { [string]$_.address -eq "0x00000000" } | Select-Object -First 1)
if ($sramDump.Count -ne 1) {
  throw "dead-loop SRAM export did not include the 0x00000000 memory dump"
}
$sramBytes = HexByteStringToBytes @($sramDump[0].bytes)
if ($sramBytes.Count -ne 0x4000) {
  throw "dead-loop SRAM export length mismatch: expected 0x4000, got $($sramBytes.Count)"
}
[IO.File]::WriteAllBytes($resolvedOutBin, [byte[]]$sramBytes)

$idcBinPath = $resolvedOutBin.Replace("\", "\\")
$idc = @"
#include <idc.idc>

static ensure_sram_segment() {
  auto start;

  start = SegStart(0x00000000);
  if (start != BADADDR) {
    return 1;
  }

  if (!AddSeg(0x00000000, 0x00004000, 0, 1, saRelByte, scPub)) {
    Warning("No segment covers 0x00000000 and AddSeg failed. Create a 16KB SRAM segment at 0 first.");
    return 0;
  }

  SegRename(0x00000000, "SRAM");
  SetSegmentType(0x00000000, SEG_CODE);
  return 1;
}

static patch_sram_file(path) {
  auto f, i, b;

  if (!ensure_sram_segment()) {
    return 0;
  }

  f = fopen(path, "rb");
  if (f == 0) {
    Warning("Failed to open SRAM dump: %s", path);
    return 0;
  }

  for (i = 0; i < 0x4000; i = i + 1) {
    b = fgetc(f);
    if (b < 0) {
      fclose(f);
      Warning("SRAM dump ended early at offset 0x%x", i);
      return 0;
    }
    PatchByte(0x00000000 + i, b);
  }

  fclose(f);
  MakeNameEx(0x00000000, "sram_deadloop_0000", SN_CHECK);
  MakeNameEx(0x00000004, "sram_deadloop_entry_after_vector", SN_CHECK);
  MakeNameEx(0x00000200, "sram_boot1_entry_image", SN_CHECK);
  MakeCode(0x00000000);
  MakeCode(0x00000200);
  Message("Patched 0x4000 bytes of dead-loop SRAM at 0x00000000 from %s\n", path);
  return 1;
}

static main() {
  auto path;

  path = "$idcBinPath";
  if (!patch_sram_file(path)) {
    path = AskFile(0, "*.bin", "Select real_nand_deadloop_sram_00000000_4000.bin");
    if (path != "") {
      patch_sram_file(path);
    }
  }
}
"@

Set-Content -LiteralPath $resolvedOutIdc -Value $idc -Encoding ASCII

Write-Host ("PASS dead-loop SRAM IDC export: pc={0} cycles={1} bin={2} idc={3}" -f
  $state.pc,
  $state.cycles,
  $resolvedOutBin,
  $resolvedOutIdc)
