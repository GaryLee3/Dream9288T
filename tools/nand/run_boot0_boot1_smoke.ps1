param(
  [string]$Emulator = ".\build-scoop\c33emu.exe",
  [string]$Dump = "D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin",
  [int]$Steps = 25000000,
  [int]$TraceTail = 4096,
  [string]$OutJson = "tools\nand\stage\real_nand_boot0_boot1.json",
  [string]$EntryOutJson = "tools\nand\stage\real_nand_boot1_entry.json",
  [string]$EntrySramBin = "tools\nand\stage\real_nand_boot1_entry_sram.bin"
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
$resolvedEntryOutJson = Resolve-RepoPath $EntryOutJson
$resolvedEntrySramBin = Resolve-RepoPath $EntrySramBin

if (-not (Test-Path -LiteralPath $resolvedEmulator)) {
  throw "emulator not found: $resolvedEmulator"
}
if (-not (Test-Path -LiteralPath $resolvedDump)) {
  throw "NAND dump not found: $resolvedDump"
}

function Invoke-C33([string[]]$Arguments, [string]$JsonPath) {
  $stdout = & $resolvedEmulator @Arguments
  if ($LASTEXITCODE -ne 0) {
    throw "emulator exited with code $LASTEXITCODE"
  }

  $jsonText = ($stdout -join "`n")
  New-Item -ItemType Directory -Force -Path (Split-Path -Parent $JsonPath) | Out-Null
  Set-Content -LiteralPath $JsonPath -Value $jsonText -Encoding ASCII
  return ($jsonText | ConvertFrom-Json)
}

$entryArgs = @(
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

$entryState = Invoke-C33 $entryArgs $resolvedEntryOutJson

if ([string]$entryState.pc -ne "0x00000200") {
  throw "boot0 did not stop at boot1 entry PC=0x00000200; actual $($entryState.pc)"
}
if ([bool]$entryState.faulted) {
  throw "boot0-to-boot1 entry run faulted"
}
if ([int64]$entryState.suppressed_unknown_accesses -ne 0) {
  throw "boot0-to-boot1 entry run suppressed unknown accesses: $($entryState.suppressed_unknown_accesses)"
}
if (@($entryState.unknown_accesses).Count -ne 0) {
  throw "boot0-to-boot1 entry run reported unknown accesses"
}

$entrySramDump = @($entryState.memory | Where-Object { [string]$_.address -eq "0x00000000" } | Select-Object -First 1)
if ($entrySramDump.Count -ne 1) {
  throw "boot0-to-boot1 entry run did not include the full SRAM dump"
}
$entrySramBytes = HexByteStringToBytes @($entrySramDump[0].bytes)
if ($entrySramBytes.Count -lt 0x4000) {
  throw "boot0-to-boot1 entry SRAM dump is too short"
}
[IO.File]::WriteAllBytes($resolvedEntrySramBin, [byte[]]$entrySramBytes)

$boot1Bytes = @($entrySramBytes[0x200..0x27f])
$expectedPrefix = [byte[]](0xc0, 0xc0, 0x04, 0x6c, 0x41, 0xa0, 0x00, 0xc0)
for ($i = 0; $i -lt $expectedPrefix.Count; $i++) {
  if ($boot1Bytes[$i] -ne $expectedPrefix[$i]) {
    throw "boot1 prefix mismatch at byte $i"
  }
}

$entryTrace = @($entryState.trace_tail)
$boot1EntryIndex = -1
for ($i = 0; $i -lt $entryTrace.Count; $i++) {
  if ([string]$entryTrace[$i].pc -eq "0x000000e8") {
    $boot1EntryIndex = $i
    break
  }
}
if ($boot1EntryIndex -lt 0) {
  throw "boot0-to-boot1 entry trace did not include the transfer instruction at PC=0x000000e8"
}

$exitArgs = @(
  "--steps", [string]$Steps,
  "--max-unknown-accesses", "80",
  "--state-json",
  "--trace-tail", [string]$TraceTail,
  "--stop-on-pc-outside", "0x00000000:0x4000",
  "--stop-on-pc-outside-after", "0x200",
  "--dump-mem", "0x00000200:0x800",
  "--entry", "0",
  "--load-nand-boot-page", "0", $resolvedDump, "0",
  "--nand-dump", $resolvedDump
)

$state = Invoke-C33 $exitArgs $resolvedOutJson

if ([bool]$state.faulted) {
  throw "boot1 exit run faulted"
}
if ([int64]$state.suppressed_unknown_accesses -ne 0) {
  throw "boot1 exit run suppressed unknown accesses: $($state.suppressed_unknown_accesses)"
}
if (@($state.unknown_accesses).Count -ne 0) {
  throw "boot1 exit run reported unknown accesses"
}

$finalPc = [Convert]::ToUInt32(([string]$state.pc).Substring(2), 16)
if ($finalPc -lt 0x4000) {
  throw "boot1 did not leave SRAM; final PC=$($state.pc)"
}

$trace = @($state.trace_tail)
if ($trace.Count -eq 0) {
  throw "boot1 exit run did not record trace tail"
}
$lastTracePc = [Convert]::ToUInt32(([string]$trace[$trace.Count - 1].pc).Substring(2), 16)
if ($lastTracePc -ge 0x4000) {
  throw "boot1 exit trace tail does not stop immediately before leaving SRAM"
}

Write-Host ("PASS boot0->boot1 smoke: entry_pc={0} exit_pc={1} cycles={2} transfer_trace_index={3} boot1_prefix={4} entry_sram={5}" -f
  $entryState.pc,
  $state.pc,
  $state.cycles,
  $boot1EntryIndex,
  (($expectedPrefix | ForEach-Object { "{0:x2}" -f $_ }) -join " "),
  $resolvedEntrySramBin)
