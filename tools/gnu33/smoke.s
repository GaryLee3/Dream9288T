        .org 0xc00000
        .long BOOT
BOOT:
        ld.w %r1,1
        ld.w %r2,2
        add  %r1,%r2
        cmp  %r1,3
        nop
