param(
  [string]$Gnu33 = $env:GNU33,
  [string]$Emulator = ".\build-scoop\c33emu.exe",
  [string]$OutDir = "tools\gnu33\stage\c_elf_smoke",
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
  $psi.EnvironmentVariables["PATH"] = "$Gnu33;" + $psi.EnvironmentVariables["PATH"]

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

function Read-U32FromMemoryDump([object]$State, [uint32]$Address) {
  $dump = @($State.memory | Where-Object { $_.address -eq ("0x{0:x8}" -f $Address) })[0]
  if ($null -eq $dump) {
    throw "missing memory dump at 0x{0:x8}" -f $Address
  }
  $bytes = @($dump.bytes)
  return [uint32](([Convert]::ToUInt32($bytes[0], 16)) -bor
    ([Convert]::ToUInt32($bytes[1], 16) -shl 8) -bor
    ([Convert]::ToUInt32($bytes[2], 16) -shl 16) -bor
    ([Convert]::ToUInt32($bytes[3], 16) -shl 24))
}

if ([string]::IsNullOrWhiteSpace($Gnu33)) {
  $Gnu33 = "C:\EPSON\GNU33"
}
$Gnu33 = (Resolve-Path -LiteralPath $Gnu33).Path
$Emulator = Resolve-RepoPath $Emulator
$OutDir = Resolve-RepoPath $OutDir
$SourceDir = Join-Path (Get-Location) "tools\gnu33\c_elf_smoke"
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$xgcc = Join-Path $Gnu33 "xgcc.exe"
$as = Join-Path $Gnu33 "as.exe"
$ld = Join-Path $Gnu33 "ld.exe"
$objdump = Join-Path $Gnu33 "objdump.exe"
foreach ($tool in @($xgcc, $as, $ld, $objdump, $Emulator)) {
  if (-not (Test-Path -LiteralPath $tool)) {
    throw "missing tool: $tool"
  }
}

$cObj = Join-Path $OutDir "smoke.o"
$startObj = Join-Path $OutDir "start.o"
$elf = Join-Path $OutDir "smoke.elf"
$dump = Join-Path $OutDir "smoke.objdump.txt"
$stateJsonPath = Join-Path $OutDir "smoke.state.json"

Invoke-Tool $xgcc @("-c", "-O2", "-mgda=0", (Join-Path $SourceDir "smoke.c"), "-o", $cObj) $OutDir $TimeoutSeconds `
  (Join-Path $OutDir "xgcc.stdout.txt") (Join-Path $OutDir "xgcc.stderr.txt") | Out-Null
Invoke-Tool $as @("-mc33-as-filter-ignore", (Join-Path $SourceDir "start.s"), "-o", $startObj) `
  $OutDir $TimeoutSeconds (Join-Path $OutDir "as.stdout.txt") (Join-Path $OutDir "as.stderr.txt") | Out-Null
Invoke-Tool $ld @("-T", (Join-Path $SourceDir "smoke.lds"), "-o", $elf, $startObj, $cObj) $OutDir $TimeoutSeconds `
  (Join-Path $OutDir "ld.stdout.txt") (Join-Path $OutDir "ld.stderr.txt") | Out-Null
Invoke-Tool $objdump @("-h", "-t", $elf) $OutDir $TimeoutSeconds $dump (Join-Path $OutDir "objdump.stderr.txt") | Out-Null

$stateJson = Invoke-Tool $Emulator @("--load-elf", $elf, "--steps", "20000", "--state-json", "--coverage",
  "--dump-mem", "0x00002000:4", "--dump-mem", "0x00002004:4", "--dump-mem", "0x00002008:4",
  "--dump-mem", "0x0000200c:4", "--dump-mem", "0x00002010:4") `
  (Get-Location).Path $TimeoutSeconds $stateJsonPath (Join-Path $OutDir "emulator.stderr.txt")
$state = $stateJson | ConvertFrom-Json

if (-not $state.halted -or $state.faulted) {
  throw "ELF smoke did not halt cleanly: halted=$($state.halted) faulted=$($state.faulted) pc=$($state.pc)"
}
if (@($state.unknown_accesses).Count -ne 0) {
  throw "ELF smoke produced unknown bus accesses"
}

$expected = @{
  0x00002000 = "0x4522e800"
  0x00002004 = "0xbcd2ff88"
  0x00002008 = "0xcd2e2a04"
  0x0000200c = "0x34de3d8c"
  0x00002010 = "0x4522e800"
}

foreach ($entry in $expected.GetEnumerator()) {
  $actual = Read-U32FromMemoryDump $state ([uint32]$entry.Key)
  $expectedValue = [Convert]::ToUInt32(([string]$entry.Value).Substring(2), 16)
  if ($actual -ne $expectedValue) {
    throw ("ELF smoke mismatch at 0x{0:x8}: expected 0x{1:x8}, got 0x{2:x8}" -f [uint32]$entry.Key,
      $expectedValue, $actual)
  }
}

$coverage = $state.instruction_coverage
Write-Host "C33 ELF smoke passed:"
Write-Host "  elf=$elf"
Write-Host "  pc=$($state.pc) cycles=$($state.cycles)"
Write-Host "  executed=$($coverage.instructions) unique_mnemonics=$($coverage.unique_mnemonics) unique_opcodes=$($coverage.unique_opcodes)"
