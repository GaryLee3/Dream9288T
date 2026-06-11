param(
  [string]$Gnu33 = $env:GNU33,
  [string]$CasesDir = "tools\gnu33\out\cases",
  [string]$StageDir = "tools\gnu33\stage",
  [string[]]$CaseName = @("alu_flags"),
  [switch]$All,
  [switch]$KeepGoing,
  [int]$ToolTimeoutSeconds = 20,
  [int]$GdbTimeoutSeconds = 45,
  [int]$CommandIntervalSeconds = 1,
  [int]$MutexTimeoutSeconds = 120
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

  foreach ($candidate in @("C:\EPSON\GNU33", "D:\Projects\9288T\epson\gnu33")) {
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

function ConvertTo-CygwinPath([string]$Path) {
  $fullPath = [System.IO.Path]::GetFullPath($Path)
  if ($fullPath -notmatch '^([A-Za-z]):\\(.*)$') {
    throw "Cannot convert path to Cygwin form: $Path"
  }
  $drive = $Matches[1].ToLowerInvariant()
  $tail = $Matches[2] -replace '\\', '/'
  return "/cygdrive/$drive/$tail"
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
    try { $process.Kill() } catch {}
    throw "$Exe timed out after $TimeoutSeconds seconds in $WorkingDirectory."
  }

  $stdout = $process.StandardOutput.ReadToEnd()
  $stderr = $process.StandardError.ReadToEnd()
  if ($process.ExitCode -ne 0) {
    throw "$Exe failed with exit code $($process.ExitCode) in $WorkingDirectory.`n$stdout`n$stderr"
  }
  return $stdout + $stderr
}

function Ensure-CaseElf([System.IO.DirectoryInfo]$CaseDir, [string]$StageRoot) {
  $name = $CaseDir.Name
  $source = Join-Path $CaseDir.FullName "$name.s"
  $linker = Join-Path $CaseDir.FullName "$name.lds"
  if (-not (Test-Path -LiteralPath $source) -or -not (Test-Path -LiteralPath $linker)) {
    throw "Missing generated source/linker input for $name. Run generate_oracle_inputs.ps1 first."
  }

  $object = Join-Path $CaseDir.FullName "$name.o"
  Remove-Item -LiteralPath $object -Force -ErrorAction SilentlyContinue
  Invoke-Gnu33Tool "as.exe" @("-mc33-as-filter-ignore", "-mc33adv", "-mc33401", "$name.s", "-o", "$name.o") $CaseDir.FullName $ToolTimeoutSeconds | Out-Null

  $stageRunName = "gdb-gui-{0}-{1}" -f $PID, ([guid]::NewGuid().ToString("N").Substring(0, 8))
  $stageDir = Join-Path $StageRoot $stageRunName
  New-Item -ItemType Directory -Force -Path $stageDir | Out-Null
  try {
    Copy-Item -LiteralPath $object -Destination (Join-Path $stageDir "case.o") -Force
    Copy-Item -LiteralPath $linker -Destination (Join-Path $stageDir "case.lds") -Force
    Invoke-Gnu33Tool "ld.exe" @("-T", "case.lds", "-o", "case.elf", "case.o") $stageDir $ToolTimeoutSeconds | Out-Null
    Copy-Item -LiteralPath (Join-Path $stageDir "case.elf") -Destination (Join-Path $CaseDir.FullName "$name.elf") -Force
  } finally {
    Remove-Item -LiteralPath $stageDir -Force -Recurse -ErrorAction SilentlyContinue
  }
}

function Write-GdbGuiCommandFile([System.IO.DirectoryInfo]$CaseDir, [object]$ExpectedState) {
  $name = $CaseDir.Name
  $commandPath = Join-Path $CaseDir.FullName "$name.gui_probe.gdb"
  $logPath = Join-Path $CaseDir.FullName "$name.gdb_gui.log"
  Remove-Item -LiteralPath $commandPath, $logPath -Force -ErrorAction SilentlyContinue

  $steps = 1
  $caseJson = Get-Content -LiteralPath (Resolve-RepoPath "tools\oracle\cases.json") -Raw | ConvertFrom-Json
  foreach ($case in @($caseJson)) {
    if ([string]$case.name -eq $name) {
      $steps = [int]$case.steps
      break
    }
  }

  $lines = New-Object System.Collections.Generic.List[string]
  $lines.Add("set confirm off")
  $lines.Add("set pagination off")
  $lines.Add("file $name.elf")
  $lines.Add("target sim")
  $lines.Add("c33 rpf $name.par")
  $lines.Add("c33 log $name.gdb_gui.log")
  $lines.Add("load")
  for ($i = 0; $i -lt 16; $i++) {
    $lines.Add("set `$r$i = 0")
  }
  $lines.Add("set `$psr = 0")
  $lines.Add("set `$sp = 0")
  $lines.Add("set `$alr = 0")
  $lines.Add("set `$ahr = 0")
  if ($null -ne $ExpectedState.PSObject.Properties["pc"]) {
    $lines.Add("break *$([string]$ExpectedState.pc)")
    $lines.Add("set `$pc = BOOT")
    $lines.Add("continue")
    $lines.Add("delete breakpoints")
  } else {
    $lines.Add("set `$pc = BOOT")
    $lines.Add("stepi $steps")
  }
  $lines.Add("info registers")
  if ($null -ne $ExpectedState.PSObject.Properties["memory"]) {
    foreach ($dump in @($ExpectedState.memory)) {
      $bytes = @($dump.bytes)
      $lines.Add(("x/{0}xb {1}" -f $bytes.Count, [string]$dump.address))
    }
  }
  $lines.Add("c33 log")
  $lines.Add("quit")
  Set-Content -LiteralPath $commandPath -Value $lines -Encoding ASCII
  return @{ CommandPath = $commandPath; LogPath = $logPath }
}

function Ensure-WindowHelpers() {
  if ("GdbGuiProbe.User32" -as [type]) {
    return
  }
  Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;

namespace GdbGuiProbe {
  public static class User32 {
    [DllImport("user32.dll", SetLastError=true, CharSet=CharSet.Auto)]
    public static extern IntPtr FindWindow(string lpClassName, string lpWindowName);

    [DllImport("user32.dll")]
    public static extern bool SetForegroundWindow(IntPtr hWnd);
  }
}
"@
}

function Stop-GdbGuiProcessesForCommand([string]$CommandPath) {
  $gdb = Join-Path $script:Gnu33Root "gdb.exe"
  $cygCommand = ConvertTo-CygwinPath $CommandPath
  $escapedCommand = [System.Management.Automation.WildcardPattern]::Escape($cygCommand)
  $targets = @(Get-CimInstance Win32_Process -Filter "name='gdb.exe'" |
    Where-Object {
      $_.ExecutablePath -eq $gdb -and
      $_.CommandLine -like "*$escapedCommand*"
    })
  foreach ($target in $targets) {
    try { Stop-Process -Id $target.ProcessId -Force -ErrorAction Stop } catch {}
  }
}

function Invoke-GdbGui([string]$CommandPath, [string]$WorkingDirectory, [string]$LogPath) {
  Ensure-WindowHelpers
  $gdb = Join-Path $script:Gnu33Root "gdb.exe"
  if (-not (Test-Path -LiteralPath $gdb)) {
    throw "Missing GNU33 GDB: $gdb"
  }

  Stop-GdbGuiProcessesForCommand $CommandPath
  $cygCommand = ConvertTo-CygwinPath $CommandPath
  $cygWorkDir = ConvertTo-CygwinPath $WorkingDirectory
  $args = @("-x", $cygCommand, "--cd=$cygWorkDir", "--c33_cmw=$CommandIntervalSeconds")

  $psi = [System.Diagnostics.ProcessStartInfo]::new()
  $psi.FileName = $gdb
  $psi.Arguments = ($args | ForEach-Object { Quote-ToolArg $_ }) -join " "
  $psi.WorkingDirectory = $WorkingDirectory
  $psi.UseShellExecute = $false
  $basePath = [System.Environment]::GetEnvironmentVariable("PATH", "Process")
  if ($null -eq $basePath) {
    $basePath = ""
  }

  $shell = New-Object -ComObject WScript.Shell
  try {
    [System.Environment]::SetEnvironmentVariable("PATH", "$script:Gnu33Root;$basePath", "Process")
    $process = [System.Diagnostics.Process]::Start($psi)
  } finally {
    [System.Environment]::SetEnvironmentVariable("PATH", $basePath, "Process")
  }

  $deadline = [DateTime]::UtcNow.AddSeconds($GdbTimeoutSeconds)
  $sentNoCount = 0
  $completedLog = $false
  $terminatedAfterLog = $false
  while (-not $process.HasExited -and [DateTime]::UtcNow -lt $deadline) {
    Start-Sleep -Milliseconds 500
    if (Test-Path -LiteralPath $LogPath) {
      $currentLog = Get-Content -LiteralPath $LogPath -Raw
      if ($currentLog -match '(?m)^\(gdb\) info registers\s*$' -and
          $currentLog -match '(?m)^\s*pc\s+(?:0x)?[0-9a-fA-F]+' -and
          $currentLog -match '(?m)^\(gdb\) c33 log\s*$') {
        $completedLog = $true
        try {
          $process.CloseMainWindow() | Out-Null
          Start-Sleep -Milliseconds 500
        } catch {}
        if (-not $process.HasExited) {
          try { $process.Kill() } catch {}
        }
        Stop-GdbGuiProcessesForCommand $CommandPath
        $terminatedAfterLog = $true
        break
      }
    }

    $dialog = [GdbGuiProbe.User32]::FindWindow("#32770", "GDB")
    if ($dialog -ne [IntPtr]::Zero) {
      [GdbGuiProbe.User32]::SetForegroundWindow($dialog) | Out-Null
      Start-Sleep -Milliseconds 100
      $shell.SendKeys("%n")
      $sentNoCount++
    }
  }

  if (-not $process.HasExited) {
    try { $process.Kill() } catch {}
    Stop-GdbGuiProcessesForCommand $CommandPath
    throw "gdb.exe timed out after $GdbTimeoutSeconds seconds. Command file: $CommandPath"
  }

  if (-not $completedLog -and $process.ExitCode -ne 0) {
    throw "gdb.exe exited with code $($process.ExitCode). Command file: $CommandPath"
  }
  if (-not (Test-Path -LiteralPath $LogPath)) {
    throw "gdb.exe completed but did not create log file: $LogPath"
  }
  $logText = Get-Content -LiteralPath $LogPath -Raw
  if ([string]::IsNullOrWhiteSpace($logText)) {
    throw "gdb.exe created an empty log file: $LogPath"
  }
  return @{ Text = $logText; SaveDialogDismissals = $sentNoCount; TerminatedAfterCompleteLog = $terminatedAfterLog }
}

function Parse-GdbRegisters([string]$LogText) {
  $registers = @{}
  foreach ($line in ($LogText -split "`r?`n")) {
    if ($line -match '^\s*(r(?:1[0-5]|[0-9])|pc|psr|sp|alr|ahr)\s+(?:0x)?([0-9a-fA-F]{1,8})(?:\s|$)') {
      $registers[$Matches[1].ToLowerInvariant()] = [Convert]::ToUInt32($Matches[2], 16)
    }
  }
  return $registers
}

function Parse-GdbMemoryBytes([string]$LogText) {
  $memory = @{}
  foreach ($line in ($LogText -split "`r?`n")) {
    if ($line -notmatch '^\s*(?:0x)?([0-9a-fA-F]{1,8})(?:\s+<[^>]+>)?:\s*(.*)$') {
      continue
    }
    $address = [Convert]::ToUInt32($Matches[1], 16)
    $rest = $Matches[2]
    $matches = [regex]::Matches($rest, '0x([0-9a-fA-F]{1,2})(?:\s|$)')
    for ($i = 0; $i -lt $matches.Count; $i++) {
      $memory[[uint32]($address + $i)] = [Convert]::ToByte($matches[$i].Groups[1].Value, 16)
    }
  }
  return $memory
}

function Parse-U32([string]$Value) {
  $text = $Value.Trim()
  if ($text.StartsWith("0x", [System.StringComparison]::OrdinalIgnoreCase)) {
    return [Convert]::ToUInt32($text.Substring(2), 16)
  }
  return [Convert]::ToUInt32($text)
}

function Assert-ExpectedRegisters([string]$Name, [hashtable]$Actual, [object]$Expected) {
  foreach ($field in @("pc", "psr", "sp", "alr", "ahr")) {
    if ($null -ne $Expected.PSObject.Properties[$field]) {
      if (-not $Actual.ContainsKey($field)) {
        throw "$Name GDB log did not contain register '$field'."
      }
      $expectedValue = Parse-U32 ([string]$Expected.$field)
      if ($Actual[$field] -ne $expectedValue) {
        throw "$Name $field mismatch. expected 0x$('{0:x8}' -f $expectedValue), actual 0x$('{0:x8}' -f $Actual[$field])."
      }
    }
  }

  if ($null -ne $Expected.PSObject.Properties["r"]) {
    foreach ($reg in $Expected.r.PSObject.Properties) {
      $name = "r$($reg.Name)"
      if (-not $Actual.ContainsKey($name)) {
        throw "$Name GDB log did not contain register '$name'."
      }
      $expectedValue = Parse-U32 ([string]$reg.Value)
      if ($Actual[$name] -ne $expectedValue) {
        throw "$Name $name mismatch. expected 0x$('{0:x8}' -f $expectedValue), actual 0x$('{0:x8}' -f $Actual[$name])."
      }
    }
  }
}

function Assert-ExpectedMemory([string]$Name, [hashtable]$Actual, [object]$Expected) {
  if ($null -eq $Expected.PSObject.Properties["memory"]) {
    return
  }

  foreach ($dump in @($Expected.memory)) {
    $baseAddress = Parse-U32 ([string]$dump.address)
    $expectedBytes = @($dump.bytes)
    for ($i = 0; $i -lt $expectedBytes.Count; $i++) {
      $address = [uint32]($baseAddress + $i)
      if (-not $Actual.ContainsKey($address)) {
        throw "$Name GDB log did not contain memory byte at 0x$('{0:x8}' -f $address)."
      }
      $expectedByte = [Convert]::ToByte(([string]$expectedBytes[$i]).Substring(2), 16)
      if ($Actual[$address] -ne $expectedByte) {
        throw "$Name memory mismatch at 0x$('{0:x8}' -f $address). expected 0x$('{0:x2}' -f $expectedByte), actual 0x$('{0:x2}' -f $Actual[$address])."
      }
    }
  }
}

$normalizedCaseNames = @()
foreach ($requestedCase in $CaseName) {
  foreach ($part in (([string]$requestedCase) -split ',')) {
    $trimmed = $part.Trim()
    if (-not [string]::IsNullOrWhiteSpace($trimmed)) {
      $normalizedCaseNames += $trimmed
    }
  }
}
if ($normalizedCaseNames.Count -eq 0) {
  throw "At least one case name is required unless -All is used."
}
$CaseName = $normalizedCaseNames

$mutex = [System.Threading.Mutex]::new($false, "Global\C33_GNU33_GDB_GUI_PROBE")
$hasMutex = $false
try {
  $hasMutex = $mutex.WaitOne([TimeSpan]::FromSeconds($MutexTimeoutSeconds))
  if (-not $hasMutex) {
    throw "Timed out waiting for the GNU33 GUI GDB probe mutex after $MutexTimeoutSeconds seconds."
  }

  $script:Gnu33Root = Resolve-Gnu33 $Gnu33
  $resolvedCasesDir = Resolve-RepoPath $CasesDir
  $resolvedStageDir = Resolve-RepoPath $StageDir
  New-Item -ItemType Directory -Force -Path $resolvedStageDir | Out-Null

  $needsGeneratedInputs = -not (Test-Path -LiteralPath $resolvedCasesDir)
  if (-not $needsGeneratedInputs -and -not $All) {
    foreach ($requestedCase in $CaseName) {
      if (-not (Test-Path -LiteralPath (Join-Path $resolvedCasesDir $requestedCase))) {
        $needsGeneratedInputs = $true
        break
      }
    }
  }
  if ($needsGeneratedInputs) {
    $generator = Join-Path $PSScriptRoot "generate_oracle_inputs.ps1"
    if (-not (Test-Path -LiteralPath $generator)) {
      throw "Missing GNU33 input generator: $generator"
    }
    & $generator -OutDir $resolvedCasesDir | Out-Null
  }

  if (-not (Test-Path -LiteralPath $resolvedCasesDir)) {
    throw "No GNU33 case directory found: $resolvedCasesDir."
  }

  if ($All) {
    $caseDirs = @(Get-ChildItem -LiteralPath $resolvedCasesDir -Directory | Sort-Object Name)
  } else {
    $caseDirs = @()
    foreach ($requestedCase in $CaseName) {
      $casePath = Join-Path $resolvedCasesDir $requestedCase
      if (-not (Test-Path -LiteralPath $casePath)) {
        throw "Unknown GNU33 case: $requestedCase"
      }
      $caseDirs += Get-Item -LiteralPath $casePath
    }
  }

  $passed = 0
  $failures = New-Object System.Collections.Generic.List[string]
  foreach ($caseDir in $caseDirs) {
    $name = $caseDir.Name
    try {
      $expectedPath = Join-Path $caseDir.FullName "$name.expected_state.json"
      if (-not (Test-Path -LiteralPath $expectedPath)) {
        throw "Missing expected state for $name."
      }
      $expected = Get-Content -LiteralPath $expectedPath -Raw | ConvertFrom-Json

      Ensure-CaseElf -CaseDir $caseDir -StageRoot $resolvedStageDir
      $paths = Write-GdbGuiCommandFile -CaseDir $caseDir -ExpectedState $expected
      $result = Invoke-GdbGui -CommandPath $paths.CommandPath -WorkingDirectory $caseDir.FullName -LogPath $paths.LogPath
      $registers = Parse-GdbRegisters $result.Text
      $memory = Parse-GdbMemoryBytes $result.Text
      Assert-ExpectedRegisters -Name $name -Actual $registers -Expected $expected
      Assert-ExpectedMemory -Name $name -Actual $memory -Expected $expected

      Write-Host ("OK {0} via GNU33 GUI GDB; log={1}; dismissed_save_dialogs={2}; terminated_after_complete_log={3}" -f $name, $paths.LogPath, $result.SaveDialogDismissals, $result.TerminatedAfterCompleteLog)
      $passed++
    } catch {
      $message = "$name`: $($_.Exception.Message)"
      if (-not $KeepGoing) {
        throw
      }
      Write-Warning ("FAIL {0}" -f $message)
      $failures.Add($message)
    }
  }

  Write-Host ("GNU33 GUI GDB probe passed {0} case(s) using {1}" -f $passed, $script:Gnu33Root)
  if ($failures.Count -gt 0) {
    throw ("GNU33 GUI GDB probe failed {0} case(s): {1}" -f $failures.Count, ($failures -join " | "))
  }
} finally {
  if ($hasMutex) {
    $mutex.ReleaseMutex()
  }
  $mutex.Dispose()
}
