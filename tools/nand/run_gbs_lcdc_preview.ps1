param(
  [string]$Emulator = "tools\nand\stage\c33emu_gbs.exe",
  [string]$Elf = "D:\mba_win\Users\Documents\bbk\epson\gbs\build\gbs.elf",
  [string]$Nand = "tools\nand\stage\gbs_hzk16_virtual_nand.bin",
  [int64]$Steps = 1000000000,
  [string]$LiveBmp = "tools\nand\stage\live_lcdc.bmp",
  [string]$LiveStatusJs = "tools\nand\stage\live_status.js",
  [string]$FinalBmp = "tools\nand\stage\gbs_live_lcdc_final.bmp",
  [int]$IntervalSteps = 250000,
  [string]$DebugOutput = "tools\nand\stage\gbs_live_lcdc.log"
)

$ErrorActionPreference = "Stop"

function Resolve-RepoPath([string]$Path) {
  if ([System.IO.Path]::IsPathRooted($Path)) {
    return $Path
  }
  return Join-Path (Get-Location) $Path
}

$resolvedEmulator = Resolve-RepoPath $Emulator
$resolvedElf = Resolve-RepoPath $Elf
$resolvedNand = Resolve-RepoPath $Nand
$resolvedLiveBmp = Resolve-RepoPath $LiveBmp
$resolvedLiveStatusJs = Resolve-RepoPath $LiveStatusJs
$resolvedFinalBmp = Resolve-RepoPath $FinalBmp
$resolvedDebugOutput = Resolve-RepoPath $DebugOutput

if (-not (Test-Path -LiteralPath $resolvedEmulator)) {
  throw "emulator not found: $resolvedEmulator"
}
if (-not (Test-Path -LiteralPath $resolvedElf)) {
  throw "ELF not found: $resolvedElf"
}
if (-not (Test-Path -LiteralPath $resolvedNand)) {
  throw "virtual NAND not found: $resolvedNand"
}
if ($IntervalSteps -le 0) {
  throw "IntervalSteps must be positive"
}

New-Item -ItemType Directory -Force -Path (Split-Path -Parent $resolvedLiveBmp) | Out-Null
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $resolvedLiveStatusJs) | Out-Null
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $resolvedFinalBmp) | Out-Null
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $resolvedDebugOutput) | Out-Null

$args = @(
  "--load-elf", $resolvedElf,
  "--entry", "0x020001d0",
  "--ttbr", "0x02000000",
  "--nand-dump", $resolvedNand,
  "--run-peripherals",
  "--steps", [string]$Steps,
  "--max-unknown-accesses", "40",
  "--debug-output", $resolvedDebugOutput,
  "--dump-lcdc-bmp", $resolvedFinalBmp, "0", "0",
  "--live-lcdc-bmp", $resolvedLiveBmp, "0", "0", [string]$IntervalSteps,
  "--live-status-js", $resolvedLiveStatusJs, [string]$IntervalSteps
)

& $resolvedEmulator @args
if ($LASTEXITCODE -ne 0) {
  throw "emulator exited with code $LASTEXITCODE"
}

Write-Host ("PASS GBS LCDC preview run: live={0} status={1} final={2}" -f $resolvedLiveBmp, $resolvedLiveStatusJs, $resolvedFinalBmp)
