param(
  [string]$CasesPath = "tools\oracle\cases.json",
  [string]$OutDir = "tools\gnu33\out\cases"
)

$ErrorActionPreference = "Stop"

function Resolve-RepoPath([string]$Path) {
  if ([System.IO.Path]::IsPathRooted($Path)) {
    return $Path
  }
  return Join-Path (Get-Location) $Path
}

function Parse-U32([string]$Value, [string]$Context = "integer literal") {
  $text = [string]$Value
  if ([string]::IsNullOrWhiteSpace($text)) {
    throw "empty $Context"
  }
  if ($text.StartsWith("0x", [System.StringComparison]::OrdinalIgnoreCase)) {
    return [Convert]::ToUInt32($text.Substring(2), 16)
  }
  return [Convert]::ToUInt32($text)
}

function Format-Hex32([uint32]$Value) {
  return ("0x{0:x8}" -f $Value)
}

function Has-Property([object]$Object, [string]$Name) {
  return $null -ne $Object -and $null -ne $Object.PSObject.Properties[$Name]
}

function Expand-Assembly([object[]]$Lines) {
  $expanded = New-Object System.Collections.Generic.List[string]
  foreach ($line in @($Lines)) {
    $text = ([string]$line).Trim()
    if ($text -match '^(.*\S)\s+x([0-9]+)$') {
      $instruction = $Matches[1]
      $count = [int]$Matches[2]
      for ($i = 0; $i -lt $count; $i++) {
        $expanded.Add($instruction)
      }
    } else {
      $expanded.Add($text)
    }
  }
  return @($expanded)
}

function Write-CaseAssembly([object]$Case, [string]$Path) {
  $lines = New-Object System.Collections.Generic.List[string]
  $lines.Add("        .text")
  $lines.Add("        .global BOOT")
  $lines.Add("        .global CASE_END")
  $lines.Add("        .long BOOT")
  $lines.Add("BOOT:")
  foreach ($asm in (Expand-Assembly @($Case.asm))) {
    $lines.Add("        $asm")
  }
  $lines.Add("CASE_END:")
  $lines.Add("        nop")
  Set-Content -LiteralPath $Path -Value $lines -Encoding ASCII
}

function Write-LinkerScript([string]$Path, [object]$Case) {
  $lines = New-Object System.Collections.Generic.List[string]
  foreach ($line in @(
    "OUTPUT_ARCH(c33)",
    "ENTRY(BOOT)",
    ""
  )) {
    $lines.Add($line)
  }

  if (Has-Property $Case "linker_symbols") {
    foreach ($symbol in $Case.linker_symbols.PSObject.Properties) {
      if ($symbol.Name -notmatch '^[A-Za-z_][A-Za-z0-9_]*$') {
        throw "invalid linker symbol name for $($Case.name): $($symbol.Name)"
      }
      $value = Format-Hex32 (Parse-U32 -Value ([string]$symbol.Value) -Context "linker symbol $($symbol.Name) for $($Case.name)")
      $lines.Add("$($symbol.Name) = $value;")
    }
    $lines.Add("")
  }

  foreach ($line in @(
    "SECTIONS",
    "{",
    "  . = 0x00c00000;",
    "  .text : { *(.text*) }",
    "}"
  )) {
    $lines.Add($line)
  }
  Set-Content -LiteralPath $Path -Value $lines -Encoding ASCII
}

function Write-ParameterFile([string]$Path) {
  $lines = @(
    "# Minimal GNU33 GDB simulator parameter file for generated C33 CPU tests.",
    "RAM   000000 003fff 00W",
    "IO    040000 04ffff 00H",
    "ROM   c00000 c0ffff 00H",
    "STACK 000000 003fff"
  )
  Set-Content -LiteralPath $Path -Value $lines -Encoding ASCII
}

function Write-GdbScript([object]$Case, [string]$Path, [string]$Name) {
  $lines = New-Object System.Collections.Generic.List[string]
  $lines.Add("set pagination off")
  $lines.Add("file $Name.elf")
  $lines.Add("target sim")
  $lines.Add("c33 rpf $Name.par")
  $lines.Add("load")
  $lines.Add("break *CASE_END")
  $lines.Add("run")
  $lines.Add("delete breakpoints")
  $lines.Add("set `$pc = BOOT")
  $lines.Add("stepi $($Case.steps)")
  $lines.Add("info registers")
  if (Has-Property $Case "dump_memory") {
    foreach ($dump in @($Case.dump_memory)) {
      $address = Format-Hex32 (Parse-U32 -Value ([string]$dump.address) -Context "dump address for $($Case.name)")
      $length = [int]$dump.length
      $lines.Add("x/$length`xb $address")
    }
  }
  $lines.Add("quit")
  Set-Content -LiteralPath $Path -Value $lines -Encoding ASCII
}

function Write-ExpectedWords([object]$Case, [string]$Path) {
  $lines = New-Object System.Collections.Generic.List[string]
  foreach ($word in @($Case.words)) {
    $value = Parse-U32 -Value ([string]$word) -Context "expected word for $($Case.name)"
    $lines.Add(("0x{0:x4}" -f ($value -band 0xffff)))
  }
  Set-Content -LiteralPath $Path -Value $lines -Encoding ASCII
}

$resolvedCasesPath = Resolve-RepoPath $CasesPath
$outPath = Resolve-RepoPath $OutDir
New-Item -ItemType Directory -Force -Path $outPath | Out-Null

$casesJson = Get-Content -LiteralPath $resolvedCasesPath -Raw
$caseDataRaw = $casesJson | ConvertFrom-Json
if ($caseDataRaw -is [System.Array]) {
  $caseData = $caseDataRaw
} else {
  $caseData = @($caseDataRaw)
}

$count = 0
foreach ($caseItem in $caseData) {
  $case = $caseItem
  $name = [string]$case.name
  $caseDir = Join-Path $outPath $name
  New-Item -ItemType Directory -Force -Path $caseDir | Out-Null

  Write-CaseAssembly -Case $case -Path (Join-Path $caseDir "$name.s")
  Write-LinkerScript -Path (Join-Path $caseDir "$name.lds") -Case $case
  Write-ParameterFile -Path (Join-Path $caseDir "$name.par")
  Write-GdbScript -Case $case -Path (Join-Path $caseDir "$name.gdb") -Name $name
  Write-ExpectedWords -Case $case -Path (Join-Path $caseDir "$name.expected_words.txt")
  $case.expect | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath (Join-Path $caseDir "$name.expected_state.json") -Encoding ASCII

  Write-Host "generated $caseDir"
  $count++
}

Write-Host "generated $count GNU33 oracle input case(s)"
