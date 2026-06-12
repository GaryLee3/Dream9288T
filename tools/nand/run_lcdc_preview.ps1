param(
  [string]$Emulator = ".\build-scoop\c33emu.exe",
  [string]$Dump = "D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin",
  [int]$Steps = 100000000,
  [string]$LiveBmp = "tools\nand\stage\live_lcdc.bmp",
  [string]$LiveStatusJs = "tools\nand\stage\live_status.js",
  [string]$FinalBmp = "tools\nand\stage\real_nand_lcdc.bmp",
  [int]$IntervalSteps = 250000,
  [int]$PeripheralQuantum = 8192,
  [switch]$NoRunPeripherals,
  [switch]$NoWaitSkip,
  [switch]$OpenPreview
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
$resolvedLiveBmp = Resolve-RepoPath $LiveBmp
$resolvedLiveStatusJs = Resolve-RepoPath $LiveStatusJs
$resolvedFinalBmp = Resolve-RepoPath $FinalBmp
$previewHtml = Resolve-RepoPath "tools\nand\screen_preview.html"

if (-not (Test-Path -LiteralPath $resolvedEmulator)) {
  throw "emulator not found: $resolvedEmulator"
}
if (-not (Test-Path -LiteralPath $resolvedDump)) {
  throw "NAND dump not found: $resolvedDump"
}
if ($IntervalSteps -le 0) {
  throw "IntervalSteps must be positive"
}
if ($PeripheralQuantum -le 0) {
  throw "PeripheralQuantum must be positive"
}

New-Item -ItemType Directory -Force -Path (Split-Path -Parent $resolvedLiveBmp) | Out-Null
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $resolvedLiveStatusJs) | Out-Null
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $resolvedFinalBmp) | Out-Null

if ($OpenPreview) {
  Start-Process -FilePath $previewHtml | Out-Null
}

$args = @(
  "--steps", [string]$Steps,
  "--max-unknown-accesses", "80",
  "--dump-lcdc-bmp", $resolvedFinalBmp, "0", "0",
  "--live-lcdc-bmp", $resolvedLiveBmp, "0", "0", [string]$IntervalSteps,
  "--live-status-js", $resolvedLiveStatusJs, [string]$IntervalSteps,
  "--entry", "0",
  "--load-nand-boot-page", "0", $resolvedDump, "0",
  "--nand-dump", $resolvedDump
)

if (-not $NoRunPeripherals) {
  $args += @("--run-peripherals", "--peripheral-quantum", [string]$PeripheralQuantum)
}
if (-not $NoWaitSkip) {
  $args += @("--skip-wait-loops", "--compress-wait-skip-steps")
}

& $resolvedEmulator @args
if ($LASTEXITCODE -ne 0) {
  throw "emulator exited with code $LASTEXITCODE"
}

if (-not (Test-Path -LiteralPath $resolvedLiveBmp)) {
  throw "live LCDC BMP was not written: $resolvedLiveBmp"
}
if (-not (Test-Path -LiteralPath $resolvedLiveStatusJs)) {
  throw "live status JS was not written: $resolvedLiveStatusJs"
}
if (-not (Test-Path -LiteralPath $resolvedFinalBmp)) {
  throw "final LCDC BMP was not written: $resolvedFinalBmp"
}

Write-Host ("PASS LCDC preview run: live={0} status={1} final={2} preview={3}" -f $resolvedLiveBmp, $resolvedLiveStatusJs, $resolvedFinalBmp, $previewHtml)
