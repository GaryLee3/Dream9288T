        .text
        .global _start
_start:
        xld.w %r15,0x00003ff0
        ld.w  %sp,%r15
        ld.w  %r15,0
        call  main
        halt
