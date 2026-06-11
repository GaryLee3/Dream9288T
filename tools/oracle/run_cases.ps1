param(
  [string]$Cases = "tools\oracle\cases.json",
  [string]$Emulator = "",
  [string]$OutDir = "tools\oracle\out"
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
    $stack = (Get-PSCallStack | Out-String).Trim()
    throw "empty integer literal while parsing`n$stack"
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

function Assert-Equal([string]$CaseName, [string]$Field, $Actual, $Expected) {
  if ($Actual -ne $Expected) {
    throw "$CaseName`: $Field expected $Expected, got $Actual"
  }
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

function Find-Emulator([string]$Requested) {
  if (-not [string]::IsNullOrWhiteSpace($Requested)) {
    return Resolve-RepoPath $Requested
  }

  $candidates = @(
    "build-gcc\c33emu.exe",
    "build-msvc\c33emu.exe"
  )
  foreach ($candidate in $candidates) {
    $path = Resolve-RepoPath $candidate
    if (Test-Path -LiteralPath $path) {
      return $path
    }
  }
  throw "Could not find c33emu.exe. Build the project first or pass -Emulator."
}

function Compare-Case([object]$Case, [object]$Actual) {
  $name = [string]$Case.name
  $expect = $Case.expect

  foreach ($field in @("pc", "psr", "sp", "alr", "ahr", "dp")) {
    if (Has-Property $expect $field) {
      Assert-Equal $name $field ([string]$Actual.$field).ToLowerInvariant() (Normalize-Hex32 ([string]$expect.$field))
    }
  }

  if (Has-Property $expect "halted") {
    Assert-Equal $name "halted" ([bool]$Actual.halted) ([bool]$expect.halted)
  }
  if (Has-Property $expect "faulted") {
    Assert-Equal $name "faulted" ([bool]$Actual.faulted) ([bool]$expect.faulted)
  }
  if (Has-Property $expect "unknown_accesses") {
    Assert-Equal $name "unknown_accesses" (@($Actual.unknown_accesses).Count) ([int]$expect.unknown_accesses)
  }

  if (Has-Property $expect "r") {
    foreach ($prop in $expect.r.PSObject.Properties) {
      $index = [int]$prop.Name
      Assert-Equal $name "r[$index]" ([string]$Actual.r[$index]).ToLowerInvariant() (Normalize-Hex32 ([string]$prop.Value))
    }
  }

  if (Has-Property $expect "memory") {
    foreach ($expectedDump in @($expect.memory)) {
      $expectedAddress = Normalize-Hex32 ([string]$expectedDump.address)
      $actualDump = @($Actual.memory) | Where-Object { ([string]$_.address).ToLowerInvariant() -eq $expectedAddress } | Select-Object -First 1
      if ($null -eq $actualDump) {
        throw "$name`: missing memory dump at $expectedAddress"
      }

      $expectedBytes = @($expectedDump.bytes)
      $actualBytes = @($actualDump.bytes)
      Assert-Equal $name "memory[$expectedAddress].length" $actualBytes.Count $expectedBytes.Count
      for ($i = 0; $i -lt $expectedBytes.Count; $i++) {
        Assert-Equal $name "memory[$expectedAddress][$i]" ([string]$actualBytes[$i]).ToLowerInvariant() (Normalize-Hex8 ([string]$expectedBytes[$i]))
      }
    }
  }
}

$casesPath = Resolve-RepoPath $Cases
$emulatorPath = Find-Emulator $Emulator
$outPath = Resolve-RepoPath $OutDir
New-Item -ItemType Directory -Force -Path $outPath | Out-Null

$msysPath = Resolve-RepoPath ".tools\msys64\ucrt64\bin"
if (Test-Path -LiteralPath $msysPath) {
  $env:PATH = "$msysPath;$env:PATH"
}

$casesJson = Get-Content -LiteralPath $casesPath -Raw
$casesDataRaw = $casesJson | ConvertFrom-Json
if ($casesDataRaw -is [System.Array]) {
  $casesData = $casesDataRaw
} else {
  $casesData = @($casesDataRaw)
}
$passed = 0

foreach ($case in $casesData) {
  $romPath = Join-Path $outPath "$($case.name).bin"
  Write-Rom $case $romPath

  $args = @("--steps", [string]$case.steps, "--state-json")
  if (Has-Property $case "dump_memory") {
    foreach ($dump in @($case.dump_memory)) {
      $args += "--dump-mem"
      $args += ("{0}:{1}" -f (Normalize-Hex32 ([string]$dump.address)), [string]$dump.length)
    }
  }
  $args += $romPath

  $output = & $emulatorPath @args
  if ($LASTEXITCODE -ne 0) {
    throw "$($case.name): emulator exited with $LASTEXITCODE`n$output"
  }

  $actual = ($output | Out-String) | ConvertFrom-Json
  Compare-Case $case $actual
  Write-Host "PASS $($case.name)"
  $passed++
}

Write-Host "PASS $passed oracle case(s)"
