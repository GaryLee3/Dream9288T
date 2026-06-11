param(
  [string]$Emulator = ".\build-scoop\c33emu.exe",
  [string]$OutDir = "tools\gnu33\stage\isa_runtime_probe",
  [int]$TimeoutSeconds = 20
)

$ErrorActionPreference = "Stop"

function Resolve-RepoPath([string]$Path) {
  if ([System.IO.Path]::IsPathRooted($Path)) {
    return $Path
  }
  return Join-Path (Get-Location) $Path
}

function Quote-ToolArg([string]$Arg) {
  if ($Arg -notmatch '[\s"]') {
    return $Arg
  }
  return '"' + ($Arg -replace '"', '\"') + '"'
}

function Invoke-Tool([string]$Exe, [string[]]$ToolArgs, [string]$WorkingDirectory, [int]$Timeout, [string]$StdoutPath,
                     [string]$StderrPath) {
  $psi = [System.Diagnostics.ProcessStartInfo]::new()
  $psi.FileName = $Exe
  $psi.Arguments = ($ToolArgs | ForEach-Object { Quote-ToolArg $_ }) -join " "
  $psi.WorkingDirectory = $WorkingDirectory
  $psi.UseShellExecute = $false
  $psi.RedirectStandardOutput = $true
  $psi.RedirectStandardError = $true

  $process = [System.Diagnostics.Process]::Start($psi)
  if (-not $process.WaitForExit($Timeout * 1000)) {
    try { $process.Kill() } catch {}
    throw "$Exe timed out after $Timeout seconds"
  }

  $stdout = $process.StandardOutput.ReadToEnd()
  $stderr = $process.StandardError.ReadToEnd()
  if ($StdoutPath) {
    $stdout | Set-Content -LiteralPath $StdoutPath -Encoding ASCII
  }
  if ($StderrPath) {
    $stderr | Set-Content -LiteralPath $StderrPath -Encoding ASCII
  }
  if ($process.ExitCode -ne 0) {
    throw "$Exe failed with exit code $($process.ExitCode). See $StdoutPath and $StderrPath."
  }
  return $stdout
}

function Write-ProbeRom([string]$Path) {
  $words = @(
    0xc004, 0x6c0f, 0xa0f1, 0x0000,
    0x0090, 0xbf80, 0x00d0,
    0x6ff1, 0x6c32, 0xb821, 0xbc21,
    0x6ff2, 0x8a23, 0x8e24, 0x8b20, 0x9720, 0x9b20,
    0x6ff1, 0x6c22, 0xa221, 0xa621, 0xae21, 0xa721, 0xab21,
    0x6c01, 0x0151,
    0x1c04, 0x1e05, 0x0000, 0x0000, 0x0740, 0x0000,
    0x0801, 0x0902, 0x0000,
    0x0a01, 0x0b02, 0x0000,
    0x0c01, 0x0d02, 0x0000,
    0x0e01, 0x0f02, 0x0000,
    0x1001, 0x1102, 0x0000,
    0x1201, 0x1302, 0x0000,
    0x1401, 0x1502, 0x0000,
    0x1601, 0x1702, 0x0000,
    0x1801, 0x1902, 0x0000,
    0x1a01, 0x1b02, 0x0000,
    0x0040
  )

  $rom = New-Object byte[] (4 + $words.Count * 2)
  $boot = 0x00c00004
  $rom[0] = [byte]($boot -band 0xff)
  $rom[1] = [byte](($boot -shr 8) -band 0xff)
  $rom[2] = [byte](($boot -shr 16) -band 0xff)
  $rom[3] = [byte](($boot -shr 24) -band 0xff)

  for ($i = 0; $i -lt $words.Count; $i++) {
    $word = [uint16]$words[$i]
    $offset = 4 + $i * 2
    $rom[$offset] = [byte]($word -band 0xff)
    $rom[$offset + 1] = [byte](($word -shr 8) -band 0xff)
  }

  [System.IO.File]::WriteAllBytes($Path, $rom)
}

function Write-U16([byte[]]$Bytes, [int]$Offset, [uint16]$Value) {
  $Bytes[$Offset] = [byte]($Value -band 0xff)
  $Bytes[$Offset + 1] = [byte](($Value -shr 8) -band 0xff)
}

function Write-U32([byte[]]$Bytes, [int]$Offset, [uint32]$Value) {
  $Bytes[$Offset] = [byte]($Value -band 0xff)
  $Bytes[$Offset + 1] = [byte](($Value -shr 8) -band 0xff)
  $Bytes[$Offset + 2] = [byte](($Value -shr 16) -band 0xff)
  $Bytes[$Offset + 3] = [byte](($Value -shr 24) -band 0xff)
}

function Write-Words([byte[]]$Bytes, [int]$Offset, [uint16[]]$Words) {
  for ($i = 0; $i -lt $Words.Count; $i++) {
    Write-U16 $Bytes ($Offset + $i * 2) $Words[$i]
  }
}

function Write-TrapProbeRom([string]$Path) {
  $rom = New-Object byte[] 0xc0
  Write-U32 $rom 0x00 0x00c00040
  Write-U32 $rom (14 * 4) 0x00c00060
  Write-Words $rom 0x40 ([uint16[]]@(0x6c11, 0x04c0))
  Write-Words $rom 0x60 ([uint16[]]@(0x6c22, 0x04c0))
  Write-Words $rom 0x80 ([uint16[]]@(0xc004, 0x6c0f, 0xa0f1, 0x0400, 0x0482, 0x0040))
  [System.IO.File]::WriteAllBytes($Path, $rom)
}

function Run-Probe([string]$Name, [string]$Rom, [string[]]$ExtraArgs) {
  $stateJsonPath = Join-Path $OutDir "$Name.state.json"
  $args = @("--steps", "400", "--state-json", "--coverage") + $ExtraArgs + @($Rom)
  $stateJson = Invoke-Tool $Emulator $args (Get-Location).Path $TimeoutSeconds $stateJsonPath `
    (Join-Path $OutDir "$Name.stderr.txt")
  $state = $stateJson | ConvertFrom-Json

  if (-not $state.halted -or $state.faulted) {
    throw "$Name did not halt cleanly: halted=$($state.halted) faulted=$($state.faulted) pc=$($state.pc)"
  }
  if (@($state.unknown_accesses).Count -ne 0) {
    throw "$Name produced unknown bus accesses"
  }

  return $state
}

$Emulator = Resolve-RepoPath $Emulator
$OutDir = Resolve-RepoPath $OutDir
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

if (-not (Test-Path -LiteralPath $Emulator)) {
  throw "missing emulator: $Emulator"
}

$rom = Join-Path $OutDir "probe.bin"
Write-ProbeRom $rom
$state = Run-Probe "probe" $rom @()

$trapRom = Join-Path $OutDir "trap_probe.bin"
Write-TrapProbeRom $trapRom
$trapState = Run-Probe "trap_probe" $trapRom @("--entry", "0x00c00080")

$coverage = $state.instruction_coverage
Write-Host "C33 ISA runtime probe passed:"
Write-Host "  rom=$rom"
Write-Host "  pc=$($state.pc) cycles=$($state.cycles)"
Write-Host "  executed=$($coverage.instructions) unique_mnemonics=$($coverage.unique_mnemonics) unique_opcodes=$($coverage.unique_opcodes)"
$trapCoverage = $trapState.instruction_coverage
Write-Host "C33 trap runtime probe passed:"
Write-Host "  rom=$trapRom"
Write-Host "  pc=$($trapState.pc) cycles=$($trapState.cycles)"
Write-Host "  executed=$($trapCoverage.instructions) unique_mnemonics=$($trapCoverage.unique_mnemonics) unique_opcodes=$($trapCoverage.unique_opcodes)"
