param(
  [string]$Gnu33 = $env:GNU33,
  [int]$TimeoutSeconds = 10,
  [switch]$AllowUnsafeRun
)

$ErrorActionPreference = "Stop"

if ([string]::IsNullOrWhiteSpace($Gnu33)) {
  $candidates = @(
    "C:\EPSON\GNU33",
    "C:\Users\Gary\Desktop\epson\gnu33"
  )
  foreach ($candidate in $candidates) {
    if (Test-Path -LiteralPath $candidate) {
      $Gnu33 = $candidate
      break
    }
  }
}

if ([string]::IsNullOrWhiteSpace($Gnu33) -or -not (Test-Path -LiteralPath $Gnu33)) {
  throw "Set GNU33 to the Epson GNU33 directory."
}

$Gnu33 = (Resolve-Path -LiteralPath $Gnu33).Path
$Work = Split-Path -Parent $MyInvocation.MyCommand.Path
$Out = Join-Path $Work "out"
New-Item -ItemType Directory -Force -Path $Out | Out-Null

$knownUnsafeRoot = "C:\Users\Gary\Desktop\epson\gnu33"
if (-not $AllowUnsafeRun -and
    $Gnu33.StartsWith($knownUnsafeRoot, [System.StringComparison]::OrdinalIgnoreCase)) {
  throw "The desktop GNU33 package is known to hang and fork repeatedly in this Codex PowerShell environment. Prefer C:\EPSON\GNU33, or pass -AllowUnsafeRun after accepting that risk. Use cleanup_leftovers.ps1 if old GNU33 processes remain."
}

function Stop-Gnu33ToolsByPath([string[]]$Names) {
  $targets = @(Get-Process -Name $Names -ErrorAction SilentlyContinue |
    Where-Object { $_.Path -and $_.Path.StartsWith($Gnu33, [System.StringComparison]::OrdinalIgnoreCase) })
  if ($targets.Count -gt 0) {
    Stop-Process -Id ($targets | Select-Object -ExpandProperty Id) -Force -ErrorAction SilentlyContinue
  }
}

function Quote-ToolArg([string]$Arg) {
  if ($Arg -notmatch '[\s"]') {
    return $Arg
  }

  return '"' + ($Arg -replace '"', '\"') + '"'
}

function Invoke-Gnu33Tool([string]$Exe, [string[]]$ToolArgs) {
  $tool = Join-Path $Gnu33 $Exe
  if (-not (Test-Path -LiteralPath $tool)) {
    throw "Missing GNU33 tool: $tool"
  }

  $stdout = Join-Path $Out "$Exe.stdout.txt"
  $stderr = Join-Path $Out "$Exe.stderr.txt"

  $psi = [System.Diagnostics.ProcessStartInfo]::new()
  $psi.FileName = $tool
  $psi.Arguments = ($ToolArgs | ForEach-Object { Quote-ToolArg $_ }) -join " "
  $psi.WorkingDirectory = $Work
  $psi.UseShellExecute = $false
  $psi.RedirectStandardOutput = $true
  $psi.RedirectStandardError = $true

  $process = [System.Diagnostics.Process]::Start($psi)
  if (-not $process.WaitForExit($TimeoutSeconds * 1000)) {
    Stop-Gnu33ToolsByPath @([System.IO.Path]::GetFileNameWithoutExtension($Exe))
    throw "$Exe timed out after $TimeoutSeconds seconds; old Cygwin runtime may be incompatible with this shell."
  }

  $process.StandardOutput.ReadToEnd() | Set-Content -LiteralPath $stdout
  $process.StandardError.ReadToEnd() | Set-Content -LiteralPath $stderr

  if ($process.ExitCode -ne 0) {
    throw "$Exe failed with exit code $($process.ExitCode). See $stdout and $stderr."
  }
}

$obj = Join-Path $Out "smoke.o"
$elf = Join-Path $Out "smoke.elf"
$dump = Join-Path $Out "smoke.dump.txt"

Invoke-Gnu33Tool "as.exe" -ToolArgs @("smoke.s", "-o", $obj)
Invoke-Gnu33Tool "ld.exe" -ToolArgs @($obj, "-T", "smoke.lds", "-o", $elf)
Invoke-Gnu33Tool "objdump.exe" -ToolArgs @("-d", $elf)

Write-Host "GNU33 smoke completed:"
Write-Host "  $obj"
Write-Host "  $elf"
Write-Host "  objdump output is in $Out\objdump.exe.stdout.txt"
