param(
  [string]$Cases = "tools\oracle\cases.json",
  [string]$Emulator = ".\build-scoop\c33emu.exe",
  [string]$OutDir = "tools\gnu33\stage\runtime_coverage",
  [switch]$NoCElfSmoke,
  [switch]$NoCElfWorkloads
)

$ErrorActionPreference = "Stop"

function Resolve-RepoPath([string]$Path) {
  if ([System.IO.Path]::IsPathRooted($Path)) {
    return $Path
  }
  return Join-Path (Get-Location) $Path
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

function Has-Property([object]$Object, [string]$Name) {
  return $null -ne $Object -and $null -ne $Object.PSObject.Properties[$Name]
}

function Write-Rom([object]$Case, [string]$Path) {
  $words = @($Case.words)
  $rom = New-Object byte[] (4 + $words.Count * 2)
  $boot = 0x00c00004
  $rom[0] = [byte]($boot -band 0xff)
  $rom[1] = [byte](($boot -shr 8) -band 0xff)
  $rom[2] = [byte](($boot -shr 16) -band 0xff)
  $rom[3] = [byte](($boot -shr 24) -band 0xff)

  for ($i = 0; $i -lt $words.Count; $i++) {
    $word = Parse-U32 $words[$i]
    $offset = 4 + $i * 2
    $rom[$offset] = [byte]($word -band 0xff)
    $rom[$offset + 1] = [byte](($word -shr 8) -band 0xff)
  }

  [System.IO.File]::WriteAllBytes($Path, $rom)
}

function Add-Coverage([object]$State, [string]$Name, [hashtable]$Totals) {
  if ($null -eq $State.instruction_coverage) {
    throw "$Name did not produce instruction coverage"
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

$casesPath = Resolve-RepoPath $Cases
$emulatorPath = Resolve-RepoPath $Emulator
$outPath = Resolve-RepoPath $OutDir
if (-not (Test-Path -LiteralPath $emulatorPath)) {
  throw "missing emulator: $emulatorPath"
}
New-Item -ItemType Directory -Force -Path $outPath | Out-Null

$casesJson = Get-Content -LiteralPath $casesPath -Raw
$casesDataRaw = $casesJson | ConvertFrom-Json
if ($casesDataRaw -is [System.Array]) {
  $casesData = $casesDataRaw
} else {
  $casesData = @($casesDataRaw)
}

$totals = @{
  instructions = [uint64]0
  mnemonics = @{}
  opcodes = @{}
  sources = New-Object System.Collections.Generic.List[object]
}

foreach ($case in $casesData) {
  $romPath = Join-Path $outPath "$($case.name).bin"
  Write-Rom $case $romPath

  $args = @("--steps", [string]$case.steps, "--state-json", "--coverage", $romPath)
  $output = & $emulatorPath @args
  if ($LASTEXITCODE -ne 0) {
    throw "$($case.name): emulator exited with $LASTEXITCODE`n$output"
  }

  $state = ($output | Out-String) | ConvertFrom-Json
  Add-Coverage $state ([string]$case.name) $totals
}

if (-not $NoCElfSmoke) {
  $cElfStatePath = Resolve-RepoPath "tools\gnu33\stage\c_elf_smoke\smoke.state.json"
  if (Test-Path -LiteralPath $cElfStatePath) {
    $state = Get-Content -LiteralPath $cElfStatePath -Raw | ConvertFrom-Json
    Add-Coverage $state "c_elf_smoke" $totals
  }
}

if (-not $NoCElfWorkloads) {
  $cElfWorkloadStatePath = Resolve-RepoPath "tools\gnu33\stage\c_elf_workloads\workloads.state.json"
  if (Test-Path -LiteralPath $cElfWorkloadStatePath) {
    $state = Get-Content -LiteralPath $cElfWorkloadStatePath -Raw | ConvertFrom-Json
    Add-Coverage $state "c_elf_workloads" $totals
  }
}

$isaProbeStatePath = Resolve-RepoPath "tools\gnu33\stage\isa_runtime_probe\probe.state.json"
if (Test-Path -LiteralPath $isaProbeStatePath) {
  $state = Get-Content -LiteralPath $isaProbeStatePath -Raw | ConvertFrom-Json
  Add-Coverage $state "isa_runtime_probe" $totals
}
$trapProbeStatePath = Resolve-RepoPath "tools\gnu33\stage\isa_runtime_probe\trap_probe.state.json"
if (Test-Path -LiteralPath $trapProbeStatePath) {
  $state = Get-Content -LiteralPath $trapProbeStatePath -Raw | ConvertFrom-Json
  Add-Coverage $state "trap_runtime_probe" $totals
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

$jsonPath = Join-Path $outPath "runtime_coverage.json"
$summary | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $jsonPath -Encoding ASCII

Write-Host "Runtime coverage summary:"
Write-Host "  sources=$($totals.sources.Count)"
Write-Host "  instructions=$($summary["instructions"])"
Write-Host "  unique_mnemonics=$($summary["unique_mnemonics"])"
Write-Host "  unique_opcodes=$($summary["unique_opcodes"])"
Write-Host "  json=$jsonPath"
