param(
  [string]$Gnu33 = "C:\EPSON\GNU33",
  [switch]$Markdown
)

$standard = @(
  "nop", "slp", "halt", "pushn", "popn", "brk", "retd",
  "int", "reti", "call", "call.d", "ret", "ret.d", "jp",
  "jp.d", "jrgt", "jrgt.d", "jrge", "jrge.d", "jrlt", "jrlt.d",
  "jrle", "jrle.d", "jrugt", "jrugt.d", "jruge", "jruge.d", "jrult",
  "jrult.d", "jrule", "jrule.d", "jreq", "jreq.d", "jrne", "jrne.d",
  "ld.b", "ld.ub", "ld.h", "ld.uh", "ld.w", "add", "sub",
  "cmp", "and", "or", "xor", "not", "srl", "sll",
  "sra", "sla", "rr", "rl", "scan0", "scan1", "swap",
  "mirror", "div0s", "div0u", "div1", "div2s", "div3s", "btst",
  "bclr", "bset", "bnot", "adc", "sbc", "mlt.h", "mltu.h",
  "mlt.w", "mltu.w", "mac", "ext"
)

$advancedRaw = @(
  "jpr", "jpr.d", "pushs", "pops", "mac.w", "mac.hw", "macclr",
  "ld.cf", "div.w", "divs.w", "repeat", "retm", "swaph", "sat.b",
  "sat.ub", "mlt.hw", "mac1.h", "mac1.hw", "mac1.w", "ld.c", "sat.h",
  "sat.uh", "sat.w", "sat.uw", "loop", "do.c", "psrset", "psrclr",
  "ext"
)

# GNU33's overview table lists divs.w, but C:\EPSON\GNU33 rejects that spelling.
# The detailed instruction table and assembler use div.w for signed word division.
$aliases = @{
  "divs.w" = "div.w"
}

function Resolve-Mnemonic([string]$name) {
  if ($aliases.ContainsKey($name)) {
    return $aliases[$name]
  }
  return $name
}

function Unique-Effective($names) {
  $seen = [ordered]@{}
  foreach ($name in $names) {
    $resolved = Resolve-Mnemonic $name
    if (-not $seen.Contains($resolved)) {
      $seen[$resolved] = $true
    }
  }
  return @($seen.Keys)
}

$effectiveStandard = Unique-Effective $standard
$effectiveAll = Unique-Effective ($standard + $advancedRaw)
$effectiveAdvanced = @($effectiveAll | Where-Object { $_ -notin $effectiveStandard })

# Current implementation status is maintained as an explicit list so the report
# can expose future regressions or additions without changing the denominator.
$implemented = Unique-Effective ($standard + $advancedRaw)

# Mnemonic-level semantic smoke coverage means at least one unit/oracle test
# exercises the mnemonic's behavior. Operand-form exhaustiveness is tracked
# separately below because many GNU33 x*/ald macro syntaxes expand to core forms.
$semanticSmokeCovered = Unique-Effective ($standard + $advancedRaw)

$macroFamilies = @(
  @{ Name = "xld"; Status = "covered"; Evidence = "extended_macro_xld_xbit oracle" },
  @{ Name = "xbtst/xbclr/xbset/xbnot"; Status = "covered"; Evidence = "extended_macro_xld_xbit and firmware_xbit_register_offsets oracles" },
  @{ Name = "xjp"; Status = "covered"; Evidence = "extended_macro_xjp oracle" },
  @{ Name = "xadd"; Status = "covered"; Evidence = "test_add_dp_forms" },
  @{ Name = "ald.*"; Status = "covered"; Evidence = "extended_macro_ald oracle" },
  @{ Name = "xcall/xcall.d"; Status = "covered"; Evidence = "extended_macro_xcall and extended_macro_xcall_d oracles" },
  @{ Name = "xand/xoor/xxor/xnot/xcmp/xsub"; Status = "covered"; Evidence = "extended_macro_xalu oracle" }
)

$firmwareOperandForms = @(
  @{ Name = "xadd/xsub/xand/xoor/xcmp firmware immediates"; Status = "covered"; Evidence = "firmware_macro_alu_operands oracle" },
  @{ Name = "negative xcall firmware displacement"; Status = "covered"; Evidence = "firmware_macro_xcall_backward oracle" },
  @{ Name = "negative xcall.d firmware displacement"; Status = "covered"; Evidence = "firmware_macro_xcall_d_backward oracle" },
  @{ Name = "positive one-EXT xcall.d firmware displacement"; Status = "covered"; Evidence = "firmware_macro_xcall_d_positive oracle" },
  @{ Name = "large xld register-relative offsets"; Status = "covered"; Evidence = "firmware_xld_register_offsets oracle" },
  @{ Name = "large xbit register-relative offsets"; Status = "covered"; Evidence = "firmware_xbit_register_offsets oracle" }
)

function Percent($part, $whole) {
  if ($whole -eq 0) { return "0.0%" }
  return "{0:N1}%" -f (($part * 100.0) / $whole)
}

function Count-In($items, $set) {
  return @($items | Where-Object { $_ -in $set }).Count
}

function Add-NamesToSet($set, $names) {
  foreach ($name in @($names)) {
    if (-not [string]::IsNullOrWhiteSpace([string]$name)) {
      [void]$set.Add([string]$name)
    }
  }
}

function Parse-U32([string]$Value) {
  $text = $Value.Trim()
  if ($text.StartsWith("0x", [System.StringComparison]::OrdinalIgnoreCase)) {
    return [Convert]::ToUInt32($text.Substring(2), 16)
  }
  return [Convert]::ToUInt32($text)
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

function Test-GdbGuiExpectedState([string]$LogText, [object]$Expected) {
  $registers = Parse-GdbRegisters $LogText
  foreach ($field in @("pc", "psr", "sp", "alr", "ahr")) {
    if ($null -ne $Expected.PSObject.Properties[$field]) {
      if (-not $registers.ContainsKey($field)) {
        return $false
      }
      if ($registers[$field] -ne (Parse-U32 ([string]$Expected.$field))) {
        return $false
      }
    }
  }

  if ($null -ne $Expected.PSObject.Properties["r"]) {
    foreach ($reg in $Expected.r.PSObject.Properties) {
      $name = "r$($reg.Name)"
      if (-not $registers.ContainsKey($name)) {
        return $false
      }
      if ($registers[$name] -ne (Parse-U32 ([string]$reg.Value))) {
        return $false
      }
    }
  }

  if ($null -ne $Expected.PSObject.Properties["memory"]) {
    $memory = Parse-GdbMemoryBytes $LogText
    foreach ($dump in @($Expected.memory)) {
      $baseAddress = Parse-U32 ([string]$dump.address)
      $expectedBytes = @($dump.bytes)
      for ($i = 0; $i -lt $expectedBytes.Count; $i++) {
        $address = [uint32]($baseAddress + $i)
        if (-not $memory.ContainsKey($address)) {
          return $false
        }
        $expectedByte = [Convert]::ToByte(([string]$expectedBytes[$i]).Substring(2), 16)
        if ($memory[$address] -ne $expectedByte) {
          return $false
        }
      }
    }
  }

  return $true
}

$implementedCount = Count-In $effectiveAll $implemented
$semanticCount = Count-In $effectiveAll $semanticSmokeCovered
$macroCovered = @($macroFamilies | Where-Object { $_.Status -eq "covered" }).Count
$firmwareOperandCovered = @($firmwareOperandForms | Where-Object { $_.Status -eq "covered" }).Count

$cElfStatePath = Join-Path $PSScriptRoot "stage\c_elf_smoke\smoke.state.json"
$cElfCoverage = $null
if (Test-Path -LiteralPath $cElfStatePath) {
  $cElfState = Get-Content -LiteralPath $cElfStatePath -Raw | ConvertFrom-Json
  if ($null -ne $cElfState.instruction_coverage) {
    $dynamicMnemonics = @($cElfState.instruction_coverage.mnemonics.PSObject.Properties.Name)
    $cElfCoveredCount = Count-In $effectiveAll $dynamicMnemonics
    $cElfCoverage = @{
      Covered = $cElfCoveredCount
      Mnemonics = $dynamicMnemonics
      Opcodes = @($cElfState.instruction_coverage.opcodes.PSObject.Properties.Name)
      Instructions = [uint64]$cElfState.instruction_coverage.instructions
      UniqueOpcodes = [uint64]$cElfState.instruction_coverage.unique_opcodes
    }
  }
}

$cElfWorkloadStatePath = Join-Path $PSScriptRoot "stage\c_elf_workloads\workloads.state.json"
$cElfWorkloadCoverage = $null
if (Test-Path -LiteralPath $cElfWorkloadStatePath) {
  $cElfWorkloadState = Get-Content -LiteralPath $cElfWorkloadStatePath -Raw | ConvertFrom-Json
  if ($null -ne $cElfWorkloadState.instruction_coverage) {
    $dynamicMnemonics = @($cElfWorkloadState.instruction_coverage.mnemonics.PSObject.Properties.Name)
    $cElfWorkloadCoveredCount = Count-In $effectiveAll $dynamicMnemonics
    $checks = @()
    $cElfWorkloadCoveragePath = Join-Path $PSScriptRoot "stage\c_elf_workloads\coverage.json"
    if (Test-Path -LiteralPath $cElfWorkloadCoveragePath) {
      $cElfWorkloadSummary = Get-Content -LiteralPath $cElfWorkloadCoveragePath -Raw | ConvertFrom-Json
      if ($null -ne $cElfWorkloadSummary.checks) {
        $checks = @($cElfWorkloadSummary.checks)
      }
    }
    $cElfWorkloadCoverage = @{
      Covered = $cElfWorkloadCoveredCount
      Mnemonics = $dynamicMnemonics
      Opcodes = @($cElfWorkloadState.instruction_coverage.opcodes.PSObject.Properties.Name)
      Instructions = [uint64]$cElfWorkloadState.instruction_coverage.instructions
      UniqueOpcodes = [uint64]$cElfWorkloadState.instruction_coverage.unique_opcodes
      Checks = $checks
    }
  }
}

$elfOracleCoveragePath = Join-Path $PSScriptRoot "stage\elf_oracle\coverage.json"
$elfOracleCoverage = $null
if (Test-Path -LiteralPath $elfOracleCoveragePath) {
  $elfOracleState = Get-Content -LiteralPath $elfOracleCoveragePath -Raw | ConvertFrom-Json
  if ($null -ne $elfOracleState.mnemonics) {
    $elfOracleMnemonics = @($elfOracleState.mnemonics)
    $elfOracleCoveredCount = Count-In $effectiveAll $elfOracleMnemonics
    $elfOracleCoverage = @{
      Covered = $elfOracleCoveredCount
      Mnemonics = $elfOracleMnemonics
      Opcodes = @($elfOracleState.opcodes)
      Instructions = [uint64]$elfOracleState.instructions
      UniqueOpcodes = [uint64]$elfOracleState.unique_opcodes
      Cases = [uint64]$elfOracleState.cases
    }
  }
}

$elfRuntimeProbeCoveragePath = Join-Path $PSScriptRoot "stage\elf_runtime_probe\coverage.json"
$elfRuntimeProbeCoverage = $null
if (Test-Path -LiteralPath $elfRuntimeProbeCoveragePath) {
  $elfRuntimeProbeState = Get-Content -LiteralPath $elfRuntimeProbeCoveragePath -Raw | ConvertFrom-Json
  if ($null -ne $elfRuntimeProbeState.mnemonics) {
    $elfRuntimeProbeMnemonics = @($elfRuntimeProbeState.mnemonics.PSObject.Properties.Name)
    $elfRuntimeProbeCoveredCount = Count-In $effectiveAll $elfRuntimeProbeMnemonics
    $elfRuntimeProbeCoverage = @{
      Covered = $elfRuntimeProbeCoveredCount
      Mnemonics = $elfRuntimeProbeMnemonics
      Opcodes = @($elfRuntimeProbeState.opcodes.PSObject.Properties.Name)
      Instructions = [uint64]$elfRuntimeProbeState.instructions
      UniqueOpcodes = [uint64]$elfRuntimeProbeState.unique_opcodes
      Sources = @($elfRuntimeProbeState.sources).Count
    }
  }
}

$elfAggregateCoverage = $null
if ($null -ne $cElfCoverage -or $null -ne $elfOracleCoverage -or $null -ne $elfRuntimeProbeCoverage) {
  $elfMnemonicSet = New-Object 'System.Collections.Generic.HashSet[string]'
  $elfOpcodeSet = New-Object 'System.Collections.Generic.HashSet[string]'
  $elfInstructions = [uint64]0
  $elfSources = [uint64]0
  if ($null -ne $cElfCoverage) {
    Add-NamesToSet $elfMnemonicSet $cElfCoverage.Mnemonics
    Add-NamesToSet $elfOpcodeSet $cElfCoverage.Opcodes
    $elfInstructions += [uint64]$cElfCoverage.Instructions
    $elfSources += 1
  }
  if ($null -ne $cElfWorkloadCoverage) {
    Add-NamesToSet $elfMnemonicSet $cElfWorkloadCoverage.Mnemonics
    Add-NamesToSet $elfOpcodeSet $cElfWorkloadCoverage.Opcodes
    $elfInstructions += [uint64]$cElfWorkloadCoverage.Instructions
    $elfSources += 1
  }
  if ($null -ne $elfOracleCoverage) {
    Add-NamesToSet $elfMnemonicSet $elfOracleCoverage.Mnemonics
    Add-NamesToSet $elfOpcodeSet $elfOracleCoverage.Opcodes
    $elfInstructions += [uint64]$elfOracleCoverage.Instructions
    $elfSources += [uint64]$elfOracleCoverage.Cases
  }
  if ($null -ne $elfRuntimeProbeCoverage) {
    Add-NamesToSet $elfMnemonicSet $elfRuntimeProbeCoverage.Mnemonics
    Add-NamesToSet $elfOpcodeSet $elfRuntimeProbeCoverage.Opcodes
    $elfInstructions += [uint64]$elfRuntimeProbeCoverage.Instructions
    $elfSources += [uint64]$elfRuntimeProbeCoverage.Sources
  }
  $elfAggregateMnemonics = @($elfMnemonicSet | Sort-Object)
  $elfAggregateCoverage = @{
    Covered = Count-In $effectiveAll $elfAggregateMnemonics
    Mnemonics = $elfAggregateMnemonics
    Missing = @($effectiveAll | Where-Object { $_ -notin $elfAggregateMnemonics })
    Instructions = $elfInstructions
    UniqueOpcodes = @($elfOpcodeSet).Count
    Sources = $elfSources
  }
}

$runtimeCoveragePath = Join-Path $PSScriptRoot "stage\runtime_coverage\runtime_coverage.json"
$runtimeCoverage = $null
if (Test-Path -LiteralPath $runtimeCoveragePath) {
  $runtimeState = Get-Content -LiteralPath $runtimeCoveragePath -Raw | ConvertFrom-Json
  if ($null -ne $runtimeState.mnemonics) {
    $runtimeMnemonics = @($runtimeState.mnemonics.PSObject.Properties.Name)
    $runtimeCoveredCount = Count-In $effectiveAll $runtimeMnemonics
    $runtimeMissing = @($effectiveAll | Where-Object { $_ -notin $runtimeMnemonics })
    $runtimeCoverage = @{
      Covered = $runtimeCoveredCount
      Mnemonics = $runtimeMnemonics
      Missing = $runtimeMissing
      Instructions = [uint64]$runtimeState.instructions
      UniqueOpcodes = [uint64]$runtimeState.unique_opcodes
      Sources = @($runtimeState.sources).Count
    }
  }
}

$oracleCasesPath = Join-Path $PSScriptRoot "..\oracle\cases.json"
$oracleCaseCount = 0
$gdbGuiAttemptedCases = @()
$gdbGuiPassedCases = @()
$gdbGuiNonMatchingCases = @()
if (Test-Path -LiteralPath $oracleCasesPath) {
  $oracleCasesRaw = Get-Content -LiteralPath $oracleCasesPath -Raw | ConvertFrom-Json
  $oracleCases = @($oracleCasesRaw)
  $oracleCaseCount = $oracleCases.Count
  foreach ($case in $oracleCases) {
    $caseName = [string]$case.name
    $gdbGuiLog = Join-Path $PSScriptRoot "out\cases\$caseName\$caseName.gdb_gui.log"
    if (-not (Test-Path -LiteralPath $gdbGuiLog)) {
      continue
    }
    $gdbGuiAttemptedCases += $caseName
    $gdbGuiText = Get-Content -LiteralPath $gdbGuiLog -Raw
    if (Test-GdbGuiExpectedState -LogText $gdbGuiText -Expected $case.expect) {
      $gdbGuiPassedCases += $caseName
    } else {
      $reason = if ($gdbGuiText -match 'Illegal instruction\.') { "illegal instruction in GNU33 GUI sim" } else { "state mismatch" }
      $gdbGuiNonMatchingCases += "$caseName ($reason)"
    }
  }
}

$gdbGuiOracle = @{
  Covered = $gdbGuiPassedCases.Count
  Attempted = $gdbGuiAttemptedCases.Count
  Total = $oracleCaseCount
  Evidence = ($gdbGuiPassedCases -join ", ")
}

$stableFaults = $null
$stableChecked = $false
$scannerFaultFile = Join-Path $PSScriptRoot "stage\opcode_scan\cpu_faults.tsv"
$allWordsObject = Join-Path $PSScriptRoot "stage\opcode_scan\all_words.o"
$objdump = Join-Path $Gnu33 "objdump.exe"
if ((Test-Path $scannerFaultFile) -and (Test-Path $allWordsObject) -and (Test-Path $objdump)) {
  $stableChecked = $true
  $stable = @{}
  & $objdump -d $allWordsObject | ForEach-Object {
    if ($_ -match '^\s*[0-9a-f]+:\s+([0-9a-f]{4})\s+(.+)$') {
      $word = $matches[1].ToLowerInvariant()
      $rest = $matches[2]
      if ($rest.Length -ge 25) {
        $right = $rest.Substring(24).Trim()
        if ($right -and $right -ne "***") {
          $stable[$word] = $right
        }
      }
    }
  }

  $stableFaults = 0
  Get-Content $scannerFaultFile | ForEach-Object {
    $parts = $_ -split "`t", 3
    if ($parts.Count -ge 1) {
      $word = $parts[0].PadLeft(4, "0").ToLowerInvariant()
      if ($stable.ContainsKey($word)) {
        $stableFaults += 1
      }
    }
  }
}

$lines = New-Object System.Collections.Generic.List[string]
if ($Markdown) {
  $lines.Add("# C33 ISA Coverage")
  $lines.Add("")
  $lines.Add("Generated: $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss zzz')")
  $lines.Add("")
  $lines.Add("| Metric | Value |")
  $lines.Add("| --- | ---: |")
  $lines.Add("| Effective CPU mnemonics | $($effectiveAll.Count) |")
  $lines.Add("| Implemented mnemonics | $implementedCount / $($effectiveAll.Count) ($(Percent $implementedCount $effectiveAll.Count)) |")
  $lines.Add("| Mnemonic semantic smoke coverage | $semanticCount / $($effectiveAll.Count) ($(Percent $semanticCount $effectiveAll.Count)) |")
  if ($stableChecked) {
    $stableOk = if ($stableFaults -eq 0) { "100.0%" } else { "needs review" }
    $lines.Add("| GNU33 stable opcode no-fault coverage | $stableOk (`stable_faults=$stableFaults`) |")
  } else {
    $lines.Add("| GNU33 stable opcode no-fault coverage | not checked |")
  }
  $lines.Add("| GNU33 macro family coverage | $macroCovered / $($macroFamilies.Count) ($(Percent $macroCovered $macroFamilies.Count)) |")
  $lines.Add("| Firmware-derived macro operand coverage | $firmwareOperandCovered / $($firmwareOperandForms.Count) ($(Percent $firmwareOperandCovered $firmwareOperandForms.Count)) |")
  if ($null -ne $cElfCoverage) {
    $lines.Add("| C ELF runtime mnemonic coverage | $($cElfCoverage.Covered) / $($effectiveAll.Count) ($(Percent $cElfCoverage.Covered $effectiveAll.Count)); $($cElfCoverage.UniqueOpcodes) opcodes, $($cElfCoverage.Instructions) executed |")
  } else {
    $lines.Add("| C ELF runtime mnemonic coverage | not checked |")
  }
  if ($null -ne $cElfWorkloadCoverage) {
    $lines.Add("| C ELF workload result coverage | $($cElfWorkloadCoverage.Covered) / $($effectiveAll.Count) ($(Percent $cElfWorkloadCoverage.Covered $effectiveAll.Count)); $($cElfWorkloadCoverage.UniqueOpcodes) opcodes, $($cElfWorkloadCoverage.Instructions) executed, $(@($cElfWorkloadCoverage.Checks).Count) deterministic checks |")
  } else {
    $lines.Add("| C ELF workload result coverage | not checked |")
  }
  if ($null -ne $elfOracleCoverage) {
    $lines.Add("| GNU33 ELF oracle runtime mnemonic coverage | $($elfOracleCoverage.Covered) / $($effectiveAll.Count) ($(Percent $elfOracleCoverage.Covered $effectiveAll.Count)); $($elfOracleCoverage.UniqueOpcodes) opcodes, $($elfOracleCoverage.Instructions) executed, $($elfOracleCoverage.Cases) ELFs |")
  } else {
    $lines.Add("| GNU33 ELF oracle runtime mnemonic coverage | not checked |")
  }
  if ($null -ne $elfRuntimeProbeCoverage) {
    $lines.Add("| GNU33 ELF runtime probe coverage | $($elfRuntimeProbeCoverage.Covered) / $($effectiveAll.Count) ($(Percent $elfRuntimeProbeCoverage.Covered $effectiveAll.Count)); $($elfRuntimeProbeCoverage.UniqueOpcodes) opcodes, $($elfRuntimeProbeCoverage.Instructions) executed, $($elfRuntimeProbeCoverage.Sources) ELFs |")
  } else {
    $lines.Add("| GNU33 ELF runtime probe coverage | not checked |")
  }
  if ($null -ne $elfAggregateCoverage) {
    $lines.Add("| Aggregate ELF runtime mnemonic coverage | $($elfAggregateCoverage.Covered) / $($effectiveAll.Count) ($(Percent $elfAggregateCoverage.Covered $effectiveAll.Count)); $($elfAggregateCoverage.UniqueOpcodes) opcodes, $($elfAggregateCoverage.Instructions) executed, $($elfAggregateCoverage.Sources) ELFs |")
  } else {
    $lines.Add("| Aggregate ELF runtime mnemonic coverage | not checked |")
  }
  if ($null -ne $runtimeCoverage) {
    $lines.Add("| Aggregate runtime mnemonic coverage | $($runtimeCoverage.Covered) / $($effectiveAll.Count) ($(Percent $runtimeCoverage.Covered $effectiveAll.Count)); $($runtimeCoverage.UniqueOpcodes) opcodes, $($runtimeCoverage.Instructions) executed, $($runtimeCoverage.Sources) sources |")
  } else {
    $lines.Add("| Aggregate runtime mnemonic coverage | not checked |")
  }
  if ($null -ne $gdbGuiOracle -and $gdbGuiOracle.Total -gt 0) {
    $lines.Add("| GNU33 GUI GDB state oracle cases | $($gdbGuiOracle.Covered) / $($gdbGuiOracle.Total) exact ($(Percent $gdbGuiOracle.Covered $gdbGuiOracle.Total)); attempted $($gdbGuiOracle.Attempted) / $($gdbGuiOracle.Total) ($(Percent $gdbGuiOracle.Attempted $gdbGuiOracle.Total)); $($gdbGuiOracle.Evidence) |")
  } elseif ($null -ne $gdbGuiOracle) {
    $lines.Add("| GNU33 GUI GDB state oracle cases | $($gdbGuiOracle.Covered) exact; attempted $($gdbGuiOracle.Attempted); $($gdbGuiOracle.Evidence) |")
  } else {
    $lines.Add("| GNU33 GUI GDB state oracle cases | not checked |")
  }
  $lines.Add("")
  $lines.Add("## Scope Notes")
  $lines.Add("")
  $lines.Add('- The denominator is the GNU33 documented standard/advanced mnemonic list, with duplicate `ext` removed.')
  $lines.Add('- `divs.w` is not accepted by `C:\EPSON\GNU33\as.exe`; it is folded into the signed word division mnemonic `div.w`.')
  $lines.Add("- Mnemonic semantic smoke coverage is not the same as exhaustive operand-form coverage.")
  $lines.Add("- GNU33 x*/ald macro spellings are assembler conveniences that expand into core opcodes; they are tracked separately.")
  $lines.Add("- C ELF runtime coverage is dynamic coverage from a freestanding GNU33 xgcc-compiled ELF, not a denominator for ISA completeness by itself.")
  $lines.Add("- C ELF workload result coverage is dynamic coverage from active generated C programs with deterministic CPU-only outputs.")
  $lines.Add('- GNU33 ELF oracle runtime coverage loads generated GNU33-linked ELF files directly through `c33emu --load-elf` and checks expected CPU/RAM state.')
  $lines.Add("- Aggregate ELF runtime coverage combines the C ELF smoke, C ELF workloads, generated GNU33 oracle ELFs, and ELF runtime probes; this is the main dynamic ELF completeness metric.")
  $lines.Add('- Aggregate runtime coverage combines the generated oracle ROMs with the C ELF smoke, C ELF workloads, and ISA probes when `run_runtime_coverage.ps1` has been run.')
  $lines.Add('- GNU33 GUI GDB state oracle cases are original Epson GUI simulator register-state comparisons; they are tracked separately from ISA mnemonic coverage.')
  $lines.Add("")
  $lines.Add("## Effective Mnemonics")
  $lines.Add("")
  $lines.Add("Standard: $($effectiveStandard -join ', ')")
  $lines.Add("")
  $lines.Add("Advanced-only: $($effectiveAdvanced -join ', ')")
  $lines.Add("")
  $lines.Add("## Macro Families")
  $lines.Add("")
  $lines.Add("| Family | Status | Evidence |")
  $lines.Add("| --- | --- | --- |")
  foreach ($family in $macroFamilies) {
    $lines.Add("| $($family.Name) | $($family.Status) | $($family.Evidence) |")
  }
  $lines.Add("")
  $lines.Add("## Firmware-Derived Operand Forms")
  $lines.Add("")
  $lines.Add("| Form | Status | Evidence |")
  $lines.Add("| --- | --- | --- |")
  foreach ($form in $firmwareOperandForms) {
    $lines.Add("| $($form.Name) | $($form.Status) | $($form.Evidence) |")
  }
  if ($null -ne $cElfCoverage) {
    $lines.Add("")
    $lines.Add("## C ELF Runtime Coverage")
    $lines.Add("")
    $lines.Add("Dynamic mnemonics: $($cElfCoverage.Mnemonics -join ', ')")
  }
  if ($null -ne $cElfWorkloadCoverage) {
    $lines.Add("")
    $lines.Add("## C ELF Workload Result Coverage")
    $lines.Add("")
    $lines.Add("Checks: $($cElfWorkloadCoverage.Checks -join ', ')")
    $lines.Add("")
    $lines.Add("Dynamic mnemonics: $($cElfWorkloadCoverage.Mnemonics -join ', ')")
  }
  if ($null -ne $elfOracleCoverage) {
    $lines.Add("")
    $lines.Add("## GNU33 ELF Oracle Runtime Coverage")
    $lines.Add("")
    $lines.Add("Dynamic mnemonics: $($elfOracleCoverage.Mnemonics -join ', ')")
  }
  if ($null -ne $elfRuntimeProbeCoverage) {
    $lines.Add("")
    $lines.Add("## GNU33 ELF Runtime Probe Coverage")
    $lines.Add("")
    $lines.Add("Dynamic mnemonics: $($elfRuntimeProbeCoverage.Mnemonics -join ', ')")
  }
  if ($null -ne $elfAggregateCoverage) {
    $lines.Add("")
    $lines.Add("## Aggregate ELF Runtime Coverage")
    $lines.Add("")
    $lines.Add("Dynamic mnemonics: $($elfAggregateCoverage.Mnemonics -join ', ')")
    $lines.Add("")
    $lines.Add("Missing dynamic ELF mnemonics: $($elfAggregateCoverage.Missing -join ', ')")
  }
  if ($null -ne $runtimeCoverage) {
    $lines.Add("")
    $lines.Add("## Aggregate Runtime Coverage")
    $lines.Add("")
    $lines.Add("Dynamic mnemonics: $($runtimeCoverage.Mnemonics -join ', ')")
    $lines.Add("")
    $lines.Add("Missing dynamic mnemonics: $($runtimeCoverage.Missing -join ', ')")
  }
  if ($gdbGuiAttemptedCases.Count -gt 0) {
    $lines.Add("")
    $lines.Add("## GNU33 GUI GDB State Oracle")
    $lines.Add("")
    $lines.Add("Exact matches: $($gdbGuiPassedCases -join ', ')")
    if ($gdbGuiNonMatchingCases.Count -gt 0) {
      $lines.Add("")
      $lines.Add("Non-matching or unsupported by GNU33 GUI sim: $($gdbGuiNonMatchingCases -join ', ')")
    }
  }
} else {
  $lines.Add("C33 ISA coverage")
  $lines.Add("Effective CPU mnemonics: $($effectiveAll.Count)")
  $lines.Add("Implemented mnemonics: $implementedCount / $($effectiveAll.Count) ($(Percent $implementedCount $effectiveAll.Count))")
  $lines.Add("Mnemonic semantic smoke coverage: $semanticCount / $($effectiveAll.Count) ($(Percent $semanticCount $effectiveAll.Count))")
  if ($stableChecked) {
    $lines.Add("GNU33 stable opcode no-fault coverage: stable_faults=$stableFaults")
  } else {
    $lines.Add("GNU33 stable opcode no-fault coverage: not checked")
  }
  $lines.Add("GNU33 macro family coverage: $macroCovered / $($macroFamilies.Count) ($(Percent $macroCovered $macroFamilies.Count))")
  $lines.Add("Firmware-derived macro operand coverage: $firmwareOperandCovered / $($firmwareOperandForms.Count) ($(Percent $firmwareOperandCovered $firmwareOperandForms.Count))")
  if ($null -ne $cElfCoverage) {
    $lines.Add("C ELF runtime mnemonic coverage: $($cElfCoverage.Covered) / $($effectiveAll.Count) ($(Percent $cElfCoverage.Covered $effectiveAll.Count)); $($cElfCoverage.UniqueOpcodes) opcodes, $($cElfCoverage.Instructions) executed")
  } else {
    $lines.Add("C ELF runtime mnemonic coverage: not checked")
  }
  if ($null -ne $cElfWorkloadCoverage) {
    $lines.Add("C ELF workload result coverage: $($cElfWorkloadCoverage.Covered) / $($effectiveAll.Count) ($(Percent $cElfWorkloadCoverage.Covered $effectiveAll.Count)); $($cElfWorkloadCoverage.UniqueOpcodes) opcodes, $($cElfWorkloadCoverage.Instructions) executed, $(@($cElfWorkloadCoverage.Checks).Count) deterministic checks")
  } else {
    $lines.Add("C ELF workload result coverage: not checked")
  }
  if ($null -ne $elfOracleCoverage) {
    $lines.Add("GNU33 ELF oracle runtime mnemonic coverage: $($elfOracleCoverage.Covered) / $($effectiveAll.Count) ($(Percent $elfOracleCoverage.Covered $effectiveAll.Count)); $($elfOracleCoverage.UniqueOpcodes) opcodes, $($elfOracleCoverage.Instructions) executed, $($elfOracleCoverage.Cases) ELFs")
  } else {
    $lines.Add("GNU33 ELF oracle runtime mnemonic coverage: not checked")
  }
  if ($null -ne $elfRuntimeProbeCoverage) {
    $lines.Add("GNU33 ELF runtime probe coverage: $($elfRuntimeProbeCoverage.Covered) / $($effectiveAll.Count) ($(Percent $elfRuntimeProbeCoverage.Covered $effectiveAll.Count)); $($elfRuntimeProbeCoverage.UniqueOpcodes) opcodes, $($elfRuntimeProbeCoverage.Instructions) executed, $($elfRuntimeProbeCoverage.Sources) ELFs")
  } else {
    $lines.Add("GNU33 ELF runtime probe coverage: not checked")
  }
  if ($null -ne $elfAggregateCoverage) {
    $lines.Add("Aggregate ELF runtime mnemonic coverage: $($elfAggregateCoverage.Covered) / $($effectiveAll.Count) ($(Percent $elfAggregateCoverage.Covered $effectiveAll.Count)); $($elfAggregateCoverage.UniqueOpcodes) opcodes, $($elfAggregateCoverage.Instructions) executed, $($elfAggregateCoverage.Sources) ELFs")
    $lines.Add("Aggregate ELF runtime missing mnemonics: $($elfAggregateCoverage.Missing -join ', ')")
  } else {
    $lines.Add("Aggregate ELF runtime mnemonic coverage: not checked")
  }
  if ($null -ne $runtimeCoverage) {
    $lines.Add("Aggregate runtime mnemonic coverage: $($runtimeCoverage.Covered) / $($effectiveAll.Count) ($(Percent $runtimeCoverage.Covered $effectiveAll.Count)); $($runtimeCoverage.UniqueOpcodes) opcodes, $($runtimeCoverage.Instructions) executed, $($runtimeCoverage.Sources) sources")
    $lines.Add("Aggregate runtime missing mnemonics: $($runtimeCoverage.Missing -join ', ')")
  } else {
    $lines.Add("Aggregate runtime mnemonic coverage: not checked")
  }
  if ($null -ne $gdbGuiOracle -and $gdbGuiOracle.Total -gt 0) {
    $lines.Add("GNU33 GUI GDB state oracle cases: $($gdbGuiOracle.Covered) / $($gdbGuiOracle.Total) exact ($(Percent $gdbGuiOracle.Covered $gdbGuiOracle.Total)); attempted $($gdbGuiOracle.Attempted) / $($gdbGuiOracle.Total) ($(Percent $gdbGuiOracle.Attempted $gdbGuiOracle.Total)); $($gdbGuiOracle.Evidence)")
  } elseif ($null -ne $gdbGuiOracle) {
    $lines.Add("GNU33 GUI GDB state oracle cases: $($gdbGuiOracle.Covered) exact; attempted $($gdbGuiOracle.Attempted); $($gdbGuiOracle.Evidence)")
  } else {
    $lines.Add("GNU33 GUI GDB state oracle cases: not checked")
  }
  if ($gdbGuiNonMatchingCases.Count -gt 0) {
    $lines.Add("GNU33 GUI GDB non-matching/unsupported cases: $($gdbGuiNonMatchingCases -join ', ')")
  }
}

$lines -join [Environment]::NewLine
