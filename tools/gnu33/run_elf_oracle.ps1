param(
  [string]$Gnu33 = $env:GNU33,
  [string]$CasesDir = "tools\gnu33\out\cases",
  [string]$CasesManifest = "tools\oracle\cases.json",
  [string]$Emulator = ".\build-scoop\c33emu.exe",
  [string]$OutDir = "tools\gnu33\stage\elf_oracle",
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

function Parse-U32([string]$Value) {
  $text = [string]$Value
  if ([string]::IsNullOrWhiteSpace($text)) {
    throw "empty integer literal"
  }
  if ($text.StartsWith("0x", [System.StringComparison]::OrdinalIgnoreCase)) {
    return [Convert]::ToUInt32($text.Substring(2), 16)
  }
  return [Convert]::ToUInt32($text)
}

function Format-Hex32([uint32]$Value) {
  return ("0x{0:x8}" -f $Value)
}

function Format-Hex8([uint32]$Value) {
  return ("0x{0:x2}" -f ($Value -band 0xff))
}

function Normalize-Hex32([string]$Value) {
  return Format-Hex32 (Parse-U32 $Value)
}

function Normalize-Hex8([string]$Value) {
  return Format-Hex8 (Parse-U32 $Value)
}

function Has-Property([object]$Object, [string]$Name) {
  return $null -ne $Object -and $null -ne $Object.PSObject.Properties[$Name]
}

function Assert-Equal([string]$CaseName, [string]$Field, $Actual, $Expected) {
  if ($Actual -ne $Expected) {
    throw "$CaseName`: $Field expected $Expected, got $Actual"
  }
}

function Compare-ExpectedState([string]$CaseName, [object]$Expected, [object]$Actual) {
  foreach ($field in @("pc", "psr", "sp", "alr", "ahr", "dp")) {
    if (Has-Property $Expected $field) {
      Assert-Equal $CaseName $field ([string]$Actual.$field).ToLowerInvariant() (Normalize-Hex32 ([string]$Expected.$field))
    }
  }

  if (Has-Property $Expected "halted") {
    Assert-Equal $CaseName "halted" ([bool]$Actual.halted) ([bool]$Expected.halted)
  }
  if (Has-Property $Expected "faulted") {
    Assert-Equal $CaseName "faulted" ([bool]$Actual.faulted) ([bool]$Expected.faulted)
  }
  if (Has-Property $Expected "unknown_accesses") {
    Assert-Equal $CaseName "unknown_accesses" (@($Actual.unknown_accesses).Count) ([int]$Expected.unknown_accesses)
  }

  if (Has-Property $Expected "r") {
    foreach ($prop in $Expected.r.PSObject.Properties) {
      $index = [int]$prop.Name
      Assert-Equal $CaseName "r[$index]" ([string]$Actual.r[$index]).ToLowerInvariant() (Normalize-Hex32 ([string]$prop.Value))
    }
  }

  if (Has-Property $Expected "memory") {
    foreach ($expectedDump in @($Expected.memory)) {
      $expectedAddress = Normalize-Hex32 ([string]$expectedDump.address)
      $actualDump = @($Actual.memory) | Where-Object { ([string]$_.address).ToLowerInvariant() -eq $expectedAddress } | Select-Object -First 1
      if ($null -eq $actualDump) {
        throw "$CaseName`: missing memory dump at $expectedAddress"
      }

      $expectedBytes = @($expectedDump.bytes)
      $actualBytes = @($actualDump.bytes)
      Assert-Equal $CaseName "memory[$expectedAddress].length" $actualBytes.Count $expectedBytes.Count
      for ($i = 0; $i -lt $expectedBytes.Count; $i++) {
        Assert-Equal $CaseName "memory[$expectedAddress][$i]" ([string]$actualBytes[$i]).ToLowerInvariant() (Normalize-Hex8 ([string]$expectedBytes[$i]))
      }
    }
  }
}

$script:Gnu33Root = Resolve-Gnu33 $Gnu33
$resolvedCasesDir = Resolve-RepoPath $CasesDir
$resolvedManifest = Resolve-RepoPath $CasesManifest
$resolvedEmulator = Resolve-RepoPath $Emulator
$resolvedOutDir = Resolve-RepoPath $OutDir

if (-not (Test-Path -LiteralPath $resolvedCasesDir)) {
  throw "No GNU33 case directories found under $resolvedCasesDir. Run generate_oracle_inputs.ps1 first."
}
if (-not (Test-Path -LiteralPath $resolvedManifest)) {
  throw "cases manifest not found: $resolvedManifest"
}
if (-not (Test-Path -LiteralPath $resolvedEmulator)) {
  throw "emulator not found: $resolvedEmulator"
}

New-Item -ItemType Directory -Force -Path $resolvedOutDir | Out-Null
$tempRoot = Join-Path (Split-Path -Parent $resolvedOutDir) ("elf-oracle-run-{0}-{1}" -f $PID, ([guid]::NewGuid().ToString("N").Substring(0, 8)))
New-Item -ItemType Directory -Force -Path $tempRoot | Out-Null

$manifestRaw = Get-Content -LiteralPath $resolvedManifest -Raw | ConvertFrom-Json
$manifestCases = if ($manifestRaw -is [System.Array]) { $manifestRaw } else { @($manifestRaw) }
$casesByName = @{}
foreach ($case in $manifestCases) {
  $casesByName[[string]$case.name] = $case
}

$caseDirs = @(Get-ChildItem -LiteralPath $resolvedCasesDir -Directory | Sort-Object Name)
if ($caseDirs.Count -eq 0) {
  throw "No GNU33 case directories found under $resolvedCasesDir. Run generate_oracle_inputs.ps1 first."
}

$mnemonics = New-Object 'System.Collections.Generic.HashSet[string]'
$opcodes = New-Object 'System.Collections.Generic.HashSet[string]'
$totalInstructions = [int64]0
$passed = 0

try {
  foreach ($caseDir in $caseDirs) {
    $name = $caseDir.Name
    if (-not $casesByName.ContainsKey($name)) {
      throw "Case $name is missing from $resolvedManifest"
    }
    $case = $casesByName[$name]

    $source = Join-Path $caseDir.FullName "$name.s"
    $linker = Join-Path $caseDir.FullName "$name.lds"
    $expectedStatePath = Join-Path $caseDir.FullName "$name.expected_state.json"
    if (-not (Test-Path -LiteralPath $source) -or -not (Test-Path -LiteralPath $linker) -or
        -not (Test-Path -LiteralPath $expectedStatePath)) {
      throw "Missing generated ELF oracle input for $name."
    }

    Get-ChildItem -LiteralPath $tempRoot -Force | Remove-Item -Force -Recurse
    Copy-Item -LiteralPath $source -Destination (Join-Path $tempRoot "case.s") -Force
    Copy-Item -LiteralPath $linker -Destination (Join-Path $tempRoot "case.lds") -Force

    Invoke-Gnu33Tool "as.exe" @("-mc33-as-filter-ignore", "-mc33adv", "-mc33401", "case.s", "-o", "case.o") $tempRoot $TimeoutSeconds | Out-Null
    Invoke-Gnu33Tool "ld.exe" @("-T", "case.lds", "-o", "case.elf", "case.o") $tempRoot $TimeoutSeconds | Out-Null

    $elfPath = Join-Path $resolvedOutDir "$name.elf"
    $statePath = Join-Path $resolvedOutDir "$name.state.json"
    Copy-Item -LiteralPath (Join-Path $tempRoot "case.elf") -Destination $elfPath -Force

    $args = @("--steps", [string]$case.steps, "--state-json", "--coverage")
    if (Has-Property $case "dump_memory") {
      foreach ($dump in @($case.dump_memory)) {
        $args += "--dump-mem"
        $args += ("{0}:{1}" -f (Normalize-Hex32 ([string]$dump.address)), [string]$dump.length)
      }
    }
    $args += "--load-elf"
    $args += $elfPath

    $stdout = & $resolvedEmulator @args
    if ($LASTEXITCODE -ne 0) {
      throw "$name`: emulator exited with $LASTEXITCODE`n$stdout"
    }
    $jsonText = ($stdout -join "`n")
    $jsonText | Set-Content -LiteralPath $statePath -Encoding ASCII

    $actual = $jsonText | ConvertFrom-Json
    $expected = Get-Content -LiteralPath $expectedStatePath -Raw | ConvertFrom-Json
    Compare-ExpectedState $name $expected $actual

    if (Has-Property $actual "instruction_coverage") {
      $coverage = $actual.instruction_coverage
      $totalInstructions += [int64]$coverage.instructions
      foreach ($prop in $coverage.mnemonics.PSObject.Properties) {
        [void]$mnemonics.Add([string]$prop.Name)
      }
      foreach ($prop in $coverage.opcodes.PSObject.Properties) {
        [void]$opcodes.Add([string]$prop.Name)
      }
    }

    Write-Host "PASS ELF $name"
    $passed++
  }
} finally {
  Remove-Item -LiteralPath $tempRoot -Force -Recurse -ErrorAction SilentlyContinue
}

$summary = [pscustomobject]@{
  cases = $passed
  instructions = $totalInstructions
  unique_mnemonics = $mnemonics.Count
  unique_opcodes = $opcodes.Count
  mnemonics = @($mnemonics | Sort-Object)
  opcodes = @($opcodes | Sort-Object)
}
$summary | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $resolvedOutDir "coverage.json") -Encoding ASCII

Write-Host ("PASS ELF oracle: cases={0} instructions={1} unique_mnemonics={2} unique_opcodes={3}" -f
  $passed, $totalInstructions, $mnemonics.Count, $opcodes.Count)
