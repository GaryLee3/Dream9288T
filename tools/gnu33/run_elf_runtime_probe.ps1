param(
  [string]$Gnu33 = $env:GNU33,
  [string]$Emulator = ".\build-scoop\c33emu.exe",
  [string]$OutDir = "tools\gnu33\stage\elf_runtime_probe",
  [int]$TimeoutSeconds = 20
)

$ErrorActionPreference = "Stop"

function Resolve-RepoPath([string]$Path) {
  if ([System.IO.Path]::IsPathRooted($Path)) {
    return $Path
  }
  return Join-Path (Get-Location) $Path
}

function Resolve-Gnu33([string]$Path) {
  if (-not [string]::IsNullOrWhiteSpace($Path) -and (Test-Path -LiteralPath $Path)) {
    return (Resolve-Path -LiteralPath $Path).Path
  }
  foreach ($candidate in @("C:\EPSON\GNU33", "C:\Users\Gary\Desktop\epson\gnu33")) {
    if (Test-Path -LiteralPath $candidate) {
      return (Resolve-Path -LiteralPath $candidate).Path
    }
  }
  throw "Set GNU33 to the Epson GNU33 directory."
}

function Quote-ToolArg([string]$Arg) {
  if ($Arg -notmatch '[\s"]') {
    return $Arg
  }
  return '"' + ($Arg -replace '"', '\"') + '"'
}

function Invoke-Gnu33Tool([string]$Exe, [string[]]$ToolArgs, [string]$WorkingDirectory, [int]$TimeoutSeconds) {
  $tool = Join-Path $script:Gnu33Root $Exe
  if (-not (Test-Path -LiteralPath $tool)) {
    throw "Missing GNU33 tool: $tool"
  }

  $psi = [System.Diagnostics.ProcessStartInfo]::new()
  $psi.FileName = $tool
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
    [System.Environment]::SetEnvironmentVariable("PATH", "$script:Gnu33Root;$basePath", "Process")
    $process = [System.Diagnostics.Process]::Start($psi)
  } finally {
    [System.Environment]::SetEnvironmentVariable("PATH", $basePath, "Process")
  }
  if (-not $process.WaitForExit($TimeoutSeconds * 1000)) {
    try { $process.Kill($true) } catch {}
    throw "$Exe timed out after $TimeoutSeconds seconds in $WorkingDirectory."
  }

  $stdout = $process.StandardOutput.ReadToEnd()
  $stderr = $process.StandardError.ReadToEnd()
  if ($process.ExitCode -ne 0) {
    throw "$Exe failed with exit code $($process.ExitCode) in $WorkingDirectory.`n$stdout`n$stderr"
  }
  return $stdout + $stderr
}

function Invoke-Emulator([string[]]$ToolArgs, [string]$StatePath) {
  $psi = [System.Diagnostics.ProcessStartInfo]::new()
  $psi.FileName = $script:EmulatorPath
  $psi.Arguments = ($ToolArgs | ForEach-Object { Quote-ToolArg $_ }) -join " "
  $psi.WorkingDirectory = (Get-Location).Path
  $psi.UseShellExecute = $false
  $psi.RedirectStandardOutput = $true
  $psi.RedirectStandardError = $true
  $process = [System.Diagnostics.Process]::Start($psi)
  if (-not $process.WaitForExit($script:TimeoutMilliseconds)) {
    try { $process.Kill($true) } catch {}
    throw "emulator timed out after $TimeoutSeconds seconds"
  }
  $stdout = $process.StandardOutput.ReadToEnd()
  $stderr = $process.StandardError.ReadToEnd()
  if ($process.ExitCode -ne 0) {
    throw "emulator failed with exit code $($process.ExitCode).`n$stdout`n$stderr"
  }
  $stdout | Set-Content -LiteralPath $StatePath -Encoding ASCII
  return $stdout | ConvertFrom-Json
}

function Format-ShortList([uint16[]]$Words) {
  $lines = New-Object System.Collections.Generic.List[string]
  for ($i = 0; $i -lt $Words.Count; $i += 8) {
    $chunk = @()
    for ($j = $i; $j -lt [Math]::Min($i + 8, $Words.Count); $j++) {
      $chunk += ("0x{0:x4}" -f $Words[$j])
    }
    $lines.Add("        .short " + ($chunk -join ", "))
  }
  return $lines -join [Environment]::NewLine
}

function Add-Coverage([object]$State, [string]$Name, [hashtable]$Totals) {
  if ($null -eq $State.instruction_coverage) {
    throw "$Name did not produce instruction coverage"
  }
  if (-not [bool]$State.halted -or [bool]$State.faulted) {
    throw "$Name did not halt cleanly: halted=$($State.halted) faulted=$($State.faulted) pc=$($State.pc)"
  }
  if (@($State.unknown_accesses).Count -ne 0) {
    throw "$Name produced unknown bus accesses"
  }

  $coverage = $State.instruction_coverage
  $Totals.instructions += [uint64]$coverage.instructions
  foreach ($prop in $coverage.mnemonics.PSObject.Properties) {
    if (-not $Totals.mnemonics.ContainsKey($prop.Name)) {
      $Totals.mnemonics[$prop.Name] = [uint64]0
    }
    $Totals.mnemonics[$prop.Name] += [uint64]$prop.Value
  }
  foreach ($prop in $coverage.opcodes.PSObject.Properties) {
    if (-not $Totals.opcodes.ContainsKey($prop.Name)) {
      $Totals.opcodes[$prop.Name] = [uint64]0
    }
    $Totals.opcodes[$prop.Name] += [uint64]$prop.Value
  }
  $Totals.sources.Add([pscustomobject]@{
    name = $Name
    instructions = [uint64]$coverage.instructions
    unique_mnemonics = [uint64]$coverage.unique_mnemonics
    unique_opcodes = [uint64]$coverage.unique_opcodes
  }) | Out-Null
}

function Ordered-Counts([hashtable]$Counts) {
  $ordered = [ordered]@{}
  foreach ($key in @($Counts.Keys | Sort-Object)) {
    $ordered[$key] = $Counts[$key]
  }
  return $ordered
}

$script:Gnu33Root = Resolve-Gnu33 $Gnu33
$script:EmulatorPath = Resolve-RepoPath $Emulator
$resolvedOutDir = Resolve-RepoPath $OutDir
$script:TimeoutMilliseconds = $TimeoutSeconds * 1000

if (-not (Test-Path -LiteralPath $script:EmulatorPath)) {
  throw "missing emulator: $script:EmulatorPath"
}
New-Item -ItemType Directory -Force -Path $resolvedOutDir | Out-Null

$probeWords = [uint16[]]@(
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

$probeAsm = @"
        .text
        .global START
START:
$(Format-ShortList $probeWords)
"@
$probeLds = @"
OUTPUT_ARCH(c33)
ENTRY(START)

SECTIONS
{
  . = 0x00c00004;
  .text : { *(.text*) }
}
"@

$trapAsm = @"
        .section .vectors, "a"
        .long HANDLER0
        .long 0
        .long 0
        .long 0
        .long 0
        .long 0
        .long 0
        .long 0
        .long 0
        .long 0
        .long 0
        .long 0
        .long 0
        .long 0
        .long HANDLER14

        .section .handler0, "ax"
        .global HANDLER0
HANDLER0:
        .short 0x6c11, 0x04c0

        .section .handler14, "ax"
        .global HANDLER14
HANDLER14:
        .short 0x6c22, 0x04c0

        .section .start, "ax"
        .global START
START:
        .short 0xc004, 0x6c0f, 0xa0f1, 0x0400, 0x0482, 0x0040
"@
$trapLds = @"
OUTPUT_ARCH(c33)
ENTRY(START)

SECTIONS
{
  . = 0x00c00000;
  .vectors : { *(.vectors*) }
  . = 0x00c00040;
  .handler0 : { *(.handler0*) }
  . = 0x00c00060;
  .handler14 : { *(.handler14*) }
  . = 0x00c00080;
  .start : { *(.start*) }
}
"@

$totals = @{
  instructions = [uint64]0
  mnemonics = @{}
  opcodes = @{}
  sources = New-Object System.Collections.Generic.List[object]
}

foreach ($probe in @(
    @{ Name = "elf_runtime_probe"; Source = $probeAsm; Linker = $probeLds; ExpectedPc = "0x00c00082" },
    @{ Name = "elf_trap_probe"; Source = $trapAsm; Linker = $trapLds; ExpectedPc = "0x00c0008c" }
  )) {
  $name = $probe.Name
  $source = Join-Path $resolvedOutDir "$name.s"
  $object = Join-Path $resolvedOutDir "$name.o"
  $linker = Join-Path $resolvedOutDir "$name.lds"
  $elf = Join-Path $resolvedOutDir "$name.elf"
  $statePath = Join-Path $resolvedOutDir "$name.state.json"

  $probe.Source | Set-Content -LiteralPath $source -Encoding ASCII
  $probe.Linker | Set-Content -LiteralPath $linker -Encoding ASCII
  Remove-Item -LiteralPath $object, $elf -Force -ErrorAction SilentlyContinue
  Invoke-Gnu33Tool "as.exe" @("-mc33-as-filter-ignore", "-mc33adv", "-mc33401", "$name.s", "-o", "$name.o") $resolvedOutDir $TimeoutSeconds | Out-Null
  Invoke-Gnu33Tool "ld.exe" @("-T", "$name.lds", "-o", "$name.elf", "$name.o") $resolvedOutDir $TimeoutSeconds | Out-Null

  $state = Invoke-Emulator @("--steps", "400", "--state-json", "--coverage", "--load-elf", $elf) $statePath
  if ([string]$state.pc -ne [string]$probe.ExpectedPc) {
    throw "$name final PC expected $($probe.ExpectedPc), got $($state.pc)"
  }
  Add-Coverage $state $name $totals
  Write-Host "PASS $name pc=$($state.pc) instructions=$($state.instruction_coverage.instructions)"
}

$mnemonics = Ordered-Counts $totals.mnemonics
$opcodes = Ordered-Counts $totals.opcodes
$summary = New-Object System.Collections.Specialized.OrderedDictionary
$summary.Add("generated", (Get-Date -Format "yyyy-MM-ddTHH:mm:sszzz"))
$summary.Add("sources", @($totals.sources.ToArray()))
$summary.Add("instructions", $totals.instructions)
$summary.Add("unique_mnemonics", @($totals.mnemonics.Keys).Count)
$summary.Add("unique_opcodes", @($totals.opcodes.Keys).Count)
$summary.Add("mnemonics", $mnemonics)
$summary.Add("opcodes", $opcodes)

$jsonPath = Join-Path $resolvedOutDir "coverage.json"
$summary | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $jsonPath -Encoding ASCII

Write-Host "PASS ELF runtime probes:"
Write-Host "  sources=$($totals.sources.Count)"
Write-Host "  instructions=$($summary["instructions"])"
Write-Host "  unique_mnemonics=$($summary["unique_mnemonics"])"
Write-Host "  unique_opcodes=$($summary["unique_opcodes"])"
Write-Host "  json=$jsonPath"
