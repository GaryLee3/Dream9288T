param(
  [string]$Gnu33 = $env:GNU33,
  [string]$Emulator = ".\build-scoop\c33emu.exe",
  [string]$OutDir = "tools\gnu33\stage\c_elf_workloads",
  [int]$TimeoutSeconds = 30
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
  $basePath = [System.Environment]::GetEnvironmentVariable("PATH", "Process")
  if ($null -eq $basePath) {
    $basePath = ""
  }
  try {
    [System.Environment]::SetEnvironmentVariable("PATH", "$Gnu33;$basePath", "Process")
    $process = [System.Diagnostics.Process]::Start($psi)
  } finally {
    [System.Environment]::SetEnvironmentVariable("PATH", $basePath, "Process")
  }
  $stdoutTask = $process.StandardOutput.ReadToEndAsync()
  $stderrTask = $process.StandardError.ReadToEndAsync()
  if (-not $process.WaitForExit($Timeout * 1000)) {
    try { $process.Kill($true) } catch { try { $process.Kill() } catch {} }
    throw "$Exe timed out after $Timeout seconds"
  }
  $process.WaitForExit()

  $stdout = $stdoutTask.Result
  $stderr = $stderrTask.Result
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

function Ordered-Counts([object]$Counts) {
  $ordered = [ordered]@{}
  foreach ($prop in @($Counts.PSObject.Properties | Sort-Object Name)) {
    $ordered[$prop.Name] = $prop.Value
  }
  return $ordered
}

if ([string]::IsNullOrWhiteSpace($Gnu33)) {
  $Gnu33 = "C:\EPSON\GNU33"
}
$Gnu33 = (Resolve-Path -LiteralPath $Gnu33).Path
$Emulator = Resolve-RepoPath $Emulator
$OutDir = Resolve-RepoPath $OutDir
$SourceDir = Join-Path (Get-Location) "tools\gnu33\c_elf_workloads"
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

$cObj = Join-Path $OutDir "workloads.o"
$startObj = Join-Path $OutDir "start.o"
$elf = Join-Path $OutDir "workloads.elf"
$dump = Join-Path $OutDir "workloads.objdump.txt"
$stateJsonPath = Join-Path $OutDir "workloads.state.json"

Invoke-Tool $xgcc @("-c", "-O2", "-mgda=0", (Join-Path $SourceDir "workloads.c"), "-o", $cObj) $OutDir `
  $TimeoutSeconds (Join-Path $OutDir "xgcc.stdout.txt") (Join-Path $OutDir "xgcc.stderr.txt") | Out-Null
Invoke-Tool $as @("-mc33-as-filter-ignore", (Join-Path $SourceDir "start.s"), "-o", $startObj) `
  $OutDir $TimeoutSeconds (Join-Path $OutDir "as.stdout.txt") (Join-Path $OutDir "as.stderr.txt") | Out-Null
Invoke-Tool $ld @("-T", (Join-Path $SourceDir "workloads.lds"), "-o", $elf, $startObj, $cObj) $OutDir `
  $TimeoutSeconds (Join-Path $OutDir "ld.stdout.txt") (Join-Path $OutDir "ld.stderr.txt") | Out-Null
Invoke-Tool $objdump @("-h", "-t", $elf) $OutDir $TimeoutSeconds $dump `
  (Join-Path $OutDir "objdump.stderr.txt") | Out-Null

$emulatorArgs = @("--load-elf", $elf, "--steps", "2000000", "--state-json", "--coverage")
for ($i = 0; $i -lt 9; ++$i) {
  $emulatorArgs += "--dump-mem"
  $emulatorArgs += ("0x{0:x8}:4" -f (0x00002000 + $i * 4))
}

$stateJson = Invoke-Tool $Emulator $emulatorArgs (Get-Location).Path $TimeoutSeconds $stateJsonPath `
  (Join-Path $OutDir "emulator.stderr.txt")
$state = $stateJson | ConvertFrom-Json

if (-not $state.halted -or $state.faulted) {
  throw "C ELF workloads did not halt cleanly: halted=$($state.halted) faulted=$($state.faulted) pc=$($state.pc)"
}
if (@($state.unknown_accesses).Count -ne 0) {
  throw "C ELF workloads produced unknown bus accesses"
}

$expected = [ordered]@{
  0x00002000 = "0x3243f6b8"
  0x00002004 = "0xcbf43926"
  0x00002008 = "0x60417109"
  0x0000200c = "0xeeb30352"
  0x00002010 = "0xdad42ea5"
  0x00002014 = "0x000021a0"
  0x00002018 = "0x8d8b847d"
  0x0000201c = "0x86848586"
  0x00002020 = "0x65a0ac3b"
}

foreach ($entry in $expected.GetEnumerator()) {
  $actual = Read-U32FromMemoryDump $state ([uint32]$entry.Key)
  $expectedValue = [Convert]::ToUInt32(([string]$entry.Value).Substring(2), 16)
  if ($actual -ne $expectedValue) {
    throw ("C ELF workload mismatch at 0x{0:x8}: expected 0x{1:x8}, got 0x{2:x8}" -f [uint32]$entry.Key,
      $expectedValue, $actual)
  }
}

$coverage = $state.instruction_coverage
$summary = [ordered]@{
  generated = (Get-Date -Format "yyyy-MM-ddTHH:mm:sszzz")
  elf = $elf
  checks = @(
    "pi_q28",
    "crc32_123456789",
    "xtea_32_rounds",
    "jpegish_dezigzag_dequant_transform",
    "composite_mix"
  )
  instructions = [uint64]$coverage.instructions
  unique_mnemonics = [uint64]$coverage.unique_mnemonics
  unique_opcodes = [uint64]$coverage.unique_opcodes
  mnemonics = (Ordered-Counts $coverage.mnemonics)
  opcodes = (Ordered-Counts $coverage.opcodes)
}
$summary | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $OutDir "coverage.json") -Encoding ASCII

Write-Host "C33 C ELF workload suite passed:"
Write-Host "  elf=$elf"
Write-Host "  checks=$($summary.checks -join ', ')"
Write-Host "  pc=$($state.pc) cycles=$($state.cycles)"
Write-Host "  executed=$($coverage.instructions) unique_mnemonics=$($coverage.unique_mnemonics) unique_opcodes=$($coverage.unique_opcodes)"
