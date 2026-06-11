param(
  [string]$Emulator = ".\build-scoop\c33emu.exe",
  [string]$Dump = "D:\Projects\9288T\epson\K9F2G08U0B-PCB0_20230524_215003.bin",
  [int]$Steps = 100000000,
  [int]$TraceTail = 64,
  [string]$ExpectedPc = "0x00000058",
  [string]$OutJson = "tools\nand\stage\real_nand_smoke.json",
  [string]$VramBmp = "",
  [string]$LcdcBmp = "",
  [string]$LiveLcdcBmp = "",
  [string]$LiveStatusJs = "",
  [int]$LiveIntervalSteps = 2000000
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
$resolvedLcdcBmp = if ($LcdcBmp -ne "") {
  Resolve-RepoPath $LcdcBmp
} elseif ($VramBmp -ne "") {
  Resolve-RepoPath $VramBmp
} else {
  ""
}
$resolvedLiveLcdcBmp = if ($LiveLcdcBmp -ne "") { Resolve-RepoPath $LiveLcdcBmp } else { "" }
$resolvedLiveStatusJs = if ($LiveStatusJs -ne "") { Resolve-RepoPath $LiveStatusJs } else { "" }

if (-not (Test-Path -LiteralPath $resolvedEmulator)) {
  throw "emulator not found: $resolvedEmulator"
}
if (-not (Test-Path -LiteralPath $resolvedDump)) {
  throw "NAND dump not found: $resolvedDump"
}
if ($LiveIntervalSteps -le 0) {
  throw "LiveIntervalSteps must be positive"
}

$args = @(
  "--steps", [string]$Steps,
  "--max-unknown-accesses", "40",
  "--state-json",
  "--trace-tail", [string]$TraceTail,
  "--dump-mem", "0x02000000:0x80",
  "--dump-mem", "0x01ffffc0:0x40",
  "--dump-mem", "0x003a0200:0x12",
  "--dump-mem", "0x01000080:0x20",
  "--dump-mem", "0x000401e0:0x20",
  "--entry", "0",
  "--load-nand-boot-page", "0", $resolvedDump, "0",
  "--nand-dump", $resolvedDump
)
if ($resolvedLcdcBmp -ne "") {
  New-Item -ItemType Directory -Force -Path (Split-Path -Parent $resolvedLcdcBmp) | Out-Null
  $args += @("--dump-lcdc-bmp", $resolvedLcdcBmp, "0", "0")
}
if ($resolvedLiveLcdcBmp -ne "") {
  New-Item -ItemType Directory -Force -Path (Split-Path -Parent $resolvedLiveLcdcBmp) | Out-Null
  $args += @("--live-lcdc-bmp", $resolvedLiveLcdcBmp, "0", "0", [string]$LiveIntervalSteps)
}
if ($resolvedLiveStatusJs -ne "") {
  New-Item -ItemType Directory -Force -Path (Split-Path -Parent $resolvedLiveStatusJs) | Out-Null
  $args += @("--live-status-js", $resolvedLiveStatusJs, [string]$LiveIntervalSteps)
}

$stdout = & $resolvedEmulator @args
if ($LASTEXITCODE -ne 0) {
  throw "emulator exited with code $LASTEXITCODE"
}

$jsonText = ($stdout -join "`n")
$state = $jsonText | ConvertFrom-Json

New-Item -ItemType Directory -Force -Path (Split-Path -Parent $resolvedOutJson) | Out-Null
Set-Content -LiteralPath $resolvedOutJson -Value $jsonText -Encoding ASCII

if ([string]$state.pc -ne $ExpectedPc) {
  throw "unexpected final PC: expected $ExpectedPc, actual $($state.pc)"
}
if (-not [bool]$state.halted) {
  throw "real NAND smoke did not halt"
}
if ([bool]$state.faulted) {
  throw "real NAND smoke faulted"
}
if ([int64]$state.suppressed_unknown_accesses -ne 0) {
  throw "real NAND smoke suppressed unknown accesses: $($state.suppressed_unknown_accesses)"
}
if (@($state.unknown_accesses).Count -ne 0) {
  throw "real NAND smoke reported unknown accesses"
}

$knlDump = @($state.memory | Where-Object { [string]$_.address -eq "0x01ffffc0" } | Select-Object -First 1)
if ($knlDump.Count -ne 1) {
  throw "real NAND smoke did not include the KNL pre-base memory dump"
}
$knlBytes = HexByteStringToBytes @($knlDump[0].bytes)
$expectedHeader = [byte[]](0x4b, 0x4e, 0x4c, 0x20)
for ($i = 0; $i -lt $expectedHeader.Count; $i++) {
  if ($knlBytes[$i] -ne $expectedHeader[$i]) {
    throw "real NAND smoke KNL header mismatch at byte $i"
  }
}

$sdramDump = @($state.memory | Where-Object { [string]$_.address -eq "0x003a0200" } | Select-Object -First 1)
if ($sdramDump.Count -ne 1) {
  throw "real NAND smoke did not include the SDRAM register dump"
}
$sdramBytes = HexByteStringToBytes @($sdramDump[0].bytes)
if (($sdramBytes[6] -band 0x80) -eq 0) {
  throw "real NAND smoke did not enable SDRAM self-refresh (SELEN)"
}
if (($sdramBytes[7] -band 0x02) -eq 0) {
  throw "real NAND smoke did not observe SDRAM self-refresh status (SELDO)"
}

if ($resolvedLcdcBmp -ne "") {
  if (-not (Test-Path -LiteralPath $resolvedLcdcBmp)) {
    throw "real NAND smoke did not write LCDC BMP: $resolvedLcdcBmp"
  }
  $header = [IO.File]::ReadAllBytes($resolvedLcdcBmp)
  if ($header.Count -lt 54 -or $header[0] -ne 0x42 -or $header[1] -ne 0x4d) {
    throw "real NAND smoke LCDC BMP header is invalid"
  }
  $width = [BitConverter]::ToInt32($header, 18)
  $height = [BitConverter]::ToInt32($header, 22)
  if ($width -le 0 -or $height -le 0) {
    throw "real NAND smoke LCDC BMP dimensions are invalid: ${width}x${height}"
  }
}
if ($resolvedLiveLcdcBmp -ne "" -and -not (Test-Path -LiteralPath $resolvedLiveLcdcBmp)) {
  throw "real NAND smoke did not write live LCDC BMP: $resolvedLiveLcdcBmp"
}
if ($resolvedLiveStatusJs -ne "" -and -not (Test-Path -LiteralPath $resolvedLiveStatusJs)) {
  throw "real NAND smoke did not write live status JS: $resolvedLiveStatusJs"
}

Write-Host ("PASS real NAND smoke: pc={0} cycles={1} halted={2} faulted={3} KNL={4}{5}{6}{7} SDRAM_SELF_REFRESH=0x{8:x2}{9:x2} LCDC_BMP={10} LIVE_LCDC_BMP={11} LIVE_STATUS_JS={12}" -f
  $state.pc,
  $state.cycles,
  $state.halted,
  $state.faulted,
  [char]$knlBytes[0], [char]$knlBytes[1], [char]$knlBytes[2], [char]$knlBytes[3],
  $sdramBytes[7], $sdramBytes[6],
  $(if ($resolvedLcdcBmp -ne "") { $resolvedLcdcBmp } else { "disabled" }),
  $(if ($resolvedLiveLcdcBmp -ne "") { $resolvedLiveLcdcBmp } else { "disabled" }),
  $(if ($resolvedLiveStatusJs -ne "") { $resolvedLiveStatusJs } else { "disabled" }))
