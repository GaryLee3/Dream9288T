param(
  [string]$Gnu33 = $env:GNU33,
  [string]$CasesDir = "tools\gnu33\out\cases",
  [string]$StageDir = "tools\gnu33\stage",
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

  $candidates = @(
    "C:\EPSON\GNU33",
    "C:\Users\Gary\Desktop\epson\gnu33"
  )
  foreach ($candidate in $candidates) {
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

function Read-ExpectedBytes([string]$WordsPath) {
  $bytes = New-Object System.Collections.Generic.List[byte]
  $boot = 0x00c00004
  foreach ($shift in 0, 8, 16, 24) {
    $bytes.Add([byte](($boot -shr $shift) -band 0xff))
  }
  foreach ($line in (Get-Content -LiteralPath $WordsPath)) {
    $text = $line.Trim()
    if ([string]::IsNullOrWhiteSpace($text)) {
      continue
    }
    $value = [Convert]::ToUInt32($text.Substring(2), 16)
    $bytes.Add([byte]($value -band 0xff))
    $bytes.Add([byte](($value -shr 8) -band 0xff))
  }
  $bytes.Add(0)
  $bytes.Add(0)
  return [byte[]]$bytes.ToArray()
}

function Read-ObjdumpTextBytes([string]$ObjdumpText) {
  $bytes = New-Object System.Collections.Generic.List[byte]
  foreach ($line in ($ObjdumpText -split "`r?`n")) {
    if ($line -notmatch '^\s*[0-9a-fA-F]+\s+') {
      continue
    }
    $parts = $line.Trim() -split '\s+'
    for ($i = 1; $i -lt $parts.Count; $i++) {
      $group = $parts[$i]
      if ($group -notmatch '^[0-9a-fA-F]{2,8}$' -or ($group.Length % 2) -ne 0) {
        break
      }
      for ($offset = 0; $offset -lt $group.Length; $offset += 2) {
        $bytes.Add([Convert]::ToByte($group.Substring($offset, 2), 16))
      }
    }
  }
  return [byte[]]$bytes.ToArray()
}

function Format-Bytes([byte[]]$Bytes) {
  return (($Bytes | ForEach-Object { "{0:x2}" -f $_ }) -join " ")
}

$script:Gnu33Root = Resolve-Gnu33 $Gnu33
$resolvedCasesDir = Resolve-RepoPath $CasesDir
$resolvedStageRoot = Resolve-RepoPath $StageDir
New-Item -ItemType Directory -Force -Path $resolvedStageRoot | Out-Null
$stageRunName = "run-{0}-{1}" -f $PID, ([guid]::NewGuid().ToString("N").Substring(0, 8))
$resolvedStageDir = Join-Path $resolvedStageRoot $stageRunName
New-Item -ItemType Directory -Force -Path $resolvedStageDir | Out-Null

$caseDirs = @(Get-ChildItem -LiteralPath $resolvedCasesDir -Directory | Sort-Object Name)
if ($caseDirs.Count -eq 0) {
  throw "No GNU33 case directories found under $resolvedCasesDir. Run generate_oracle_inputs.ps1 first."
}

$passed = 0
foreach ($caseDir in $caseDirs) {
  $name = $caseDir.Name
  $source = Join-Path $caseDir.FullName "$name.s"
  $object = Join-Path $caseDir.FullName "$name.o"
  $expectedWords = Join-Path $caseDir.FullName "$name.expected_words.txt"
  if (-not (Test-Path -LiteralPath $source) -or -not (Test-Path -LiteralPath $expectedWords)) {
    throw "Missing generated input for $name."
  }

  Remove-Item -LiteralPath $object -Force -ErrorAction SilentlyContinue
  Invoke-Gnu33Tool "as.exe" @("-mc33-as-filter-ignore", "-mc33adv", "-mc33401", "$name.s", "-o", "$name.o") $caseDir.FullName $TimeoutSeconds | Out-Null

  Get-ChildItem -LiteralPath $resolvedStageDir -Force | Remove-Item -Force -Recurse
  Copy-Item -LiteralPath $object -Destination (Join-Path $resolvedStageDir "case.o") -Force
  Copy-Item -LiteralPath (Join-Path $caseDir.FullName "$name.lds") -Destination (Join-Path $resolvedStageDir "case.lds") -Force

  Invoke-Gnu33Tool "ld.exe" @("-T", "case.lds", "-o", "case.elf", "case.o") $resolvedStageDir $TimeoutSeconds | Out-Null
  $dump = Invoke-Gnu33Tool "objdump.exe" @("-s", "case.elf") $resolvedStageDir $TimeoutSeconds
  $dump | Set-Content -LiteralPath (Join-Path $caseDir.FullName "$name.gnu33.dump.txt") -Encoding ASCII

  $actual = Read-ObjdumpTextBytes $dump
  $expected = Read-ExpectedBytes $expectedWords
  if ($actual.Length -ne $expected.Length) {
    throw "$name GNU33 byte count mismatch. expected $($expected.Length), actual $($actual.Length).`nexpected: $(Format-Bytes $expected)`nactual:   $(Format-Bytes $actual)"
  }
  for ($i = 0; $i -lt $expected.Length; $i++) {
    if ($actual[$i] -ne $expected[$i]) {
      throw "$name GNU33 byte mismatch at offset $i. expected 0x$('{0:x2}' -f $expected[$i]), actual 0x$('{0:x2}' -f $actual[$i]).`nexpected: $(Format-Bytes $expected)`nactual:   $(Format-Bytes $actual)"
    }
  }

  Write-Host "OK $name"
  $passed++
}

Write-Host "GNU33 assembly oracle passed $passed case(s) using $script:Gnu33Root"

Remove-Item -LiteralPath $resolvedStageDir -Force -Recurse -ErrorAction SilentlyContinue
