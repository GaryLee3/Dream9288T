param(
  [string]$Emulator = ".\build-scoop\c33emu.exe",
  [string]$Dump = "D:\workspace\retro\bbk_9288T\K9F2G08U0B-PCB0_20230524_215003.bin",
  [int]$Steps = 20000000,
  [int]$TraceTail = 32,
  [string]$OutJson = "tools\nand\stage\real_nand_key_wake.json",
  [string]$DebugOutput = "tools\nand\stage\real_nand_key_wake.log"
)

$ErrorActionPreference = "Stop"

function Resolve-RepoPath([string]$Path) {
  if ([System.IO.Path]::IsPathRooted($Path)) {
    return $Path
  }
  return Join-Path (Get-Location) $Path
}

$resolvedEmulator = Resolve-RepoPath $Emulator
$resolvedDump = Resolve-RepoPath $Dump
$resolvedOutJson = Resolve-RepoPath $OutJson
$resolvedDebugOutput = Resolve-RepoPath $DebugOutput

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
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $resolvedDebugOutput) | Out-Null

$args = @(
  "--steps", [string]$Steps,
  "--max-unknown-accesses", "80",
  "--state-json",
  "--trace-tail", [string]$TraceTail,
  "--dump-mem", "0x00040280:0x40",
  "--dump-mem", "0x000019c0:0x40",
  "--entry", "0",
  "--load-nand-boot-page", "0", $resolvedDump, "0",
  "--nand-dump", $resolvedDump,
  "--run-peripherals",
  "--skip-wait-loops",
  "--compress-wait-skip-steps",
  "--wake-key1-on-halt",
  "--wake-key1-release-steps", "2000000",
  "--debug-output", $resolvedDebugOutput
)

$stdout = & $resolvedEmulator @args
if ($LASTEXITCODE -ne 0) {
  throw "emulator exited with code $LASTEXITCODE"
}

$jsonText = ($stdout -join "`n")
$state = $jsonText | ConvertFrom-Json
Set-Content -LiteralPath $resolvedOutJson -Value $jsonText -Encoding ASCII

if ([string]$state.pc -eq "0x00000058") {
  throw "key wake smoke did not advance beyond the initial HALT2 idle PC"
}
if ([bool]$state.halted) {
  throw "key wake smoke unexpectedly ended halted"
}
if ([bool]$state.faulted) {
  throw "key wake smoke faulted"
}
if ([int64]$state.cycles -le 19097610) {
  throw "key wake smoke did not run beyond the boot-idle cycle milestone"
}
if ([int64]$state.suppressed_unknown_accesses -ne 0) {
  throw "key wake smoke suppressed unknown accesses: $($state.suppressed_unknown_accesses)"
}
if (@($state.unknown_accesses).Count -ne 0) {
  throw "key wake smoke reported unknown accesses"
}

$debugText = Get-Content -LiteralPath $resolvedDebugOutput -Raw
if ($debugText -notmatch "pc=0x0000094a") {
  throw "key wake smoke did not exercise the framed NAND byte-copy skip"
}
if ($debugText -notmatch "kind=sleep") {
  throw "key wake smoke did not exercise the low-RAM sleep wake skip"
}

Write-Host ("PASS key wake smoke: pc={0} cycles={1} halted={2} faulted={3} JSON={4} LOG={5}" -f
  $state.pc,
  $state.cycles,
  $state.halted,
  $state.faulted,
  $resolvedOutJson,
  $resolvedDebugOutput)
