# C33 ISA Coverage

Generated: 2026-06-11 19:44:50 +08:00

| Metric | Value |
| --- | ---: |
| Effective CPU mnemonics | 101 |
| Implemented mnemonics | 101 / 101 (100.0%) |
| Mnemonic semantic smoke coverage | 101 / 101 (100.0%) |
| GNU33 stable opcode no-fault coverage | 100.0% (stable_faults=0) |
| GNU33 macro family coverage | 7 / 7 (100.0%) |
| Firmware-derived macro operand coverage | 6 / 6 (100.0%) |
| C ELF runtime mnemonic coverage | 18 / 101 (17.8%); 68 opcodes, 594 executed |
| C ELF workload result coverage | 30 / 101 (29.7%); 372 opcodes, 41503 executed, 5 deterministic checks |
| GNU33 ELF oracle runtime mnemonic coverage | 56 / 101 (55.4%); 246 opcodes, 441 executed, 41 ELFs |
| GNU33 ELF runtime probe coverage | 46 / 101 (45.5%); 53 opcodes, 71 executed, 2 ELFs |
| Aggregate ELF runtime mnemonic coverage | 101 / 101 (100.0%); 663 opcodes, 42609 executed, 45 ELFs |
| Aggregate runtime mnemonic coverage | 101 / 101 (100.0%); 663 opcodes, 42609 executed, 45 sources |
| GNU33 GUI GDB state oracle cases | 17 / 41 exact (41.5%); attempted 41 / 41 (100.0%); alu_flags, ext_immediate, memory_word_roundtrip, bit_operation_memory, extended_macro_xjp, extended_macro_xalu, extended_macro_xcall, extended_macro_xcall_d, firmware_macro_alu_operands, firmware_macro_xcall_backward, firmware_macro_xcall_d_backward, firmware_macro_xcall_d_positive, firmware_xbit_register_offsets, call_ret_stack, multiply_signed_word, mac_signed_halfwords, divide_unsigned_word |

## Scope Notes

- The denominator is the GNU33 documented standard/advanced mnemonic list, with duplicate `ext` removed.
- `divs.w` is not accepted by `C:\EPSON\GNU33\as.exe`; it is folded into the signed word division mnemonic `div.w`.
- Mnemonic semantic smoke coverage is not the same as exhaustive operand-form coverage.
- GNU33 x*/ald macro spellings are assembler conveniences that expand into core opcodes; they are tracked separately.
- C ELF runtime coverage is dynamic coverage from a freestanding GNU33 xgcc-compiled ELF, not a denominator for ISA completeness by itself.
- C ELF workload result coverage is dynamic coverage from active generated C programs with deterministic CPU-only outputs.
- GNU33 ELF oracle runtime coverage loads generated GNU33-linked ELF files directly through `c33emu --load-elf` and checks expected CPU/RAM state.
- Aggregate ELF runtime coverage combines the C ELF smoke, C ELF workloads, generated GNU33 oracle ELFs, and ELF runtime probes; this is the main dynamic ELF completeness metric.
- Aggregate runtime coverage combines the generated oracle ROMs with the C ELF smoke, C ELF workloads, and ISA probes when `run_runtime_coverage.ps1` has been run.
- GNU33 GUI GDB state oracle cases are original Epson GUI simulator register-state comparisons; they are tracked separately from ISA mnemonic coverage.

## Effective Mnemonics

Standard: nop, slp, halt, pushn, popn, brk, retd, int, reti, call, call.d, ret, ret.d, jp, jp.d, jrgt, jrgt.d, jrge, jrge.d, jrlt, jrlt.d, jrle, jrle.d, jrugt, jrugt.d, jruge, jruge.d, jrult, jrult.d, jrule, jrule.d, jreq, jreq.d, jrne, jrne.d, ld.b, ld.ub, ld.h, ld.uh, ld.w, add, sub, cmp, and, or, xor, not, srl, sll, sra, sla, rr, rl, scan0, scan1, swap, mirror, div0s, div0u, div1, div2s, div3s, btst, bclr, bset, bnot, adc, sbc, mlt.h, mltu.h, mlt.w, mltu.w, mac, ext

Advanced-only: jpr, jpr.d, pushs, pops, mac.w, mac.hw, macclr, ld.cf, div.w, repeat, retm, swaph, sat.b, sat.ub, mlt.hw, mac1.h, mac1.hw, mac1.w, ld.c, sat.h, sat.uh, sat.w, sat.uw, loop, do.c, psrset, psrclr

## Macro Families

| Family | Status | Evidence |
| --- | --- | --- |
| xld | covered | extended_macro_xld_xbit oracle |
| xbtst/xbclr/xbset/xbnot | covered | extended_macro_xld_xbit and firmware_xbit_register_offsets oracles |
| xjp | covered | extended_macro_xjp oracle |
| xadd | covered | test_add_dp_forms |
| ald.* | covered | extended_macro_ald oracle |
| xcall/xcall.d | covered | extended_macro_xcall and extended_macro_xcall_d oracles |
| xand/xoor/xxor/xnot/xcmp/xsub | covered | extended_macro_xalu oracle |

## Firmware-Derived Operand Forms

| Form | Status | Evidence |
| --- | --- | --- |
| xadd/xsub/xand/xoor/xcmp firmware immediates | covered | firmware_macro_alu_operands oracle |
| negative xcall firmware displacement | covered | firmware_macro_xcall_backward oracle |
| negative xcall.d firmware displacement | covered | firmware_macro_xcall_d_backward oracle |
| positive one-EXT xcall.d firmware displacement | covered | firmware_macro_xcall_d_positive oracle |
| large xld register-relative offsets | covered | firmware_xld_register_offsets oracle |
| large xbit register-relative offsets | covered | firmware_xbit_register_offsets oracle |

## C ELF Runtime Coverage

Dynamic mnemonics: add, call, call.d, cmp, ext, halt, jp.d, jrlt.d, jrule.d, ld.w, popn, pushn, ret, rl, sll, srl, sub, xor

## C ELF Workload Result Coverage

Checks: pi_q28, crc32_123456789, xtea_32_rounds, jpegish_dezigzag_dequant_transform, composite_mix

Dynamic mnemonics: add, and, call, call.d, cmp, ext, halt, jp.d, jreq, jrge.d, jrgt, jrle, jrle.d, jrlt, jrlt.d, jrult.d, ld.b, ld.ub, ld.w, mlt.w, not, or, popn, pushn, ret, sll, sra, srl, sub, xor

## GNU33 ELF Oracle Runtime Coverage

Dynamic mnemonics: add, and, bclr, bnot, bset, btst, call, call.d, cmp, div.w, div0u, div1, divu.w, do.c, ext, jp, jpr, jpr.d, jreq.d, ld.b, ld.c, ld.cf, ld.h, ld.ub, ld.uh, ld.w, loop, mac, mac.w, mac1.w, macclr, mirror, mlt.hw, mlt.w, not, or, pop, psrset, push, repeat, ret, retd, retm, rl, rr, sat.b, sat.h, sat.ub, sat.uh, sat.uw, sat.w, sla, sll, sra, srl, sub, swap, swaph, xor

## GNU33 ELF Runtime Probe Coverage

Dynamic mnemonics: adc, brk, call, div0s, div2s, div3s, ext, int, jp, jreq, jreq.d, jrge, jrge.d, jrgt, jrgt.d, jrle, jrle.d, jrlt, jrlt.d, jrne, jrne.d, jruge, jruge.d, jrugt, jrugt.d, jrule, jrule.d, jrult, jrult.d, ld.w, mac.hw, mac1.h, mac1.hw, mlt.h, mltu.h, mltu.w, nop, pops, psrclr, pushs, ret.d, reti, sbc, scan0, scan1, slp

## Aggregate ELF Runtime Coverage

Dynamic mnemonics: adc, add, and, bclr, bnot, brk, bset, btst, call, call.d, cmp, div.w, div0s, div0u, div1, div2s, div3s, divu.w, do.c, ext, halt, int, jp, jp.d, jpr, jpr.d, jreq, jreq.d, jrge, jrge.d, jrgt, jrgt.d, jrle, jrle.d, jrlt, jrlt.d, jrne, jrne.d, jruge, jruge.d, jrugt, jrugt.d, jrule, jrule.d, jrult, jrult.d, ld.b, ld.c, ld.cf, ld.h, ld.ub, ld.uh, ld.w, loop, mac, mac.hw, mac.w, mac1.h, mac1.hw, mac1.w, macclr, mirror, mlt.h, mlt.hw, mlt.w, mltu.h, mltu.w, nop, not, or, pop, popn, pops, psrclr, psrset, push, pushn, pushs, repeat, ret, ret.d, retd, reti, retm, rl, rr, sat.b, sat.h, sat.ub, sat.uh, sat.uw, sat.w, sbc, scan0, scan1, sla, sll, slp, sra, srl, sub, swap, swaph, xor

Missing dynamic ELF mnemonics: 

## Aggregate Runtime Coverage

Dynamic mnemonics: adc, add, and, bclr, bnot, brk, bset, btst, call, call.d, cmp, div.w, div0s, div0u, div1, div2s, div3s, divu.w, do.c, ext, halt, int, jp, jp.d, jpr, jpr.d, jreq, jreq.d, jrge, jrge.d, jrgt, jrgt.d, jrle, jrle.d, jrlt, jrlt.d, jrne, jrne.d, jruge, jruge.d, jrugt, jrugt.d, jrule, jrule.d, jrult, jrult.d, ld.b, ld.c, ld.cf, ld.h, ld.ub, ld.uh, ld.w, loop, mac, mac.hw, mac.w, mac1.h, mac1.hw, mac1.w, macclr, mirror, mlt.h, mlt.hw, mlt.w, mltu.h, mltu.w, nop, not, or, pop, popn, pops, psrclr, psrset, push, pushn, pushs, repeat, ret, ret.d, retd, reti, retm, rl, rr, sat.b, sat.h, sat.ub, sat.uh, sat.uw, sat.w, sbc, scan0, scan1, sla, sll, slp, sra, srl, sub, swap, swaph, xor

Missing dynamic mnemonics: 

## GNU33 GUI GDB State Oracle

Exact matches: alu_flags, ext_immediate, memory_word_roundtrip, bit_operation_memory, extended_macro_xjp, extended_macro_xalu, extended_macro_xcall, extended_macro_xcall_d, firmware_macro_alu_operands, firmware_macro_xcall_backward, firmware_macro_xcall_d_backward, firmware_macro_xcall_d_positive, firmware_xbit_register_offsets, call_ret_stack, multiply_signed_word, mac_signed_halfwords, divide_unsigned_word

Non-matching or unsupported by GNU33 GUI sim: extended_macro_xld_xbit (state mismatch), extended_macro_ald (illegal instruction in GNU33 GUI sim), firmware_xld_register_offsets (state mismatch), push_pop_macclr (illegal instruction in GNU33 GUI sim), dp_special_register (illegal instruction in GNU33 GUI sim), add_dp (illegal instruction in GNU33 GUI sim), delayed_branch_slot (state mismatch), mlt_hw_mac1 (illegal instruction in GNU33 GUI sim), swaph_psrset (illegal instruction in GNU33 GUI sim), shift_rotate_swap_mirror (illegal instruction in GNU33 GUI sim), saturation_bounds (illegal instruction in GNU33 GUI sim), retd_debug_stack (illegal instruction in GNU33 GUI sim), retm_interrupt_stack (illegal instruction in GNU33 GUI sim), mac_word_stream (illegal instruction in GNU33 GUI sim), div_word_forms (illegal instruction in GNU33 GUI sim), dp_relative_adv_load_store (illegal instruction in GNU33 GUI sim), coprocessor_forms (illegal instruction in GNU33 GUI sim), repeat_loop_forms (illegal instruction in GNU33 GUI sim), loop_immediate_forms (illegal instruction in GNU33 GUI sim), jpr_relative_register (illegal instruction in GNU33 GUI sim), jpr_delayed_register (illegal instruction in GNU33 GUI sim), advanced_special_register_moves (illegal instruction in GNU33 GUI sim), adv_ext_memory_forms (illegal instruction in GNU33 GUI sim), adv_ext_prefix_forms (illegal instruction in GNU33 GUI sim)
