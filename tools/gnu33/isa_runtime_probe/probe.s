        .text
        .global _start
_start:
        .half 0xc004        ; ext 4
        .half 0x6c0f        ; ld.w %r15,0 -> 0x100 with EXT
        .half 0xa0f1        ; ld.w %sp,%r15
        .half 0x0000        ; nop

        .half 0x0090        ; pushs %psr
        .half 0xbf80        ; psrclr 0
        .half 0x00d0        ; pops %psr

        .half 0x6ff1        ; ld.w %r1,-1
        .half 0x6c32        ; ld.w %r2,3
        .half 0xb821        ; adc %r1,%r2
        .half 0xbc21        ; sbc %r1,%r2

        .half 0x6ff2        ; ld.w %r2,-1
        .half 0x8a23        ; scan0 %r3,%r2
        .half 0x8e24        ; scan1 %r4,%r2
        .half 0x8b20        ; div0s %r2
        .half 0x9720        ; div2s %r2
        .half 0x9b20        ; div3s %r2

        .half 0x6ff1        ; ld.w %r1,-1
        .half 0x6c22        ; ld.w %r2,2
        .half 0xa221        ; mlt.h %r1,%r2
        .half 0xa621        ; mltu.h %r1,%r2
        .half 0xae21        ; mltu.w %r1,%r2
        .half 0xa721        ; mac1.h %r1,%r2
        .half 0xab21        ; mac1.hw %r1,%r2

        .half 0x6c01        ; ld.w %r1,0
        .half 0x0151        ; mac.hw %r1

        .half 0x1c04        ; call +8 bytes
        .half 0x1e05        ; jp +10 bytes after ret.d returns here
        .half 0x0000        ; padding
        .half 0x0000        ; padding
        .half 0x0740        ; ret.d
        .half 0x0000        ; ret.d delay slot

        .half 0x0801        ; jrgt +2 bytes
        .half 0x0902        ; jrgt.d +4 bytes
        .half 0x0000        ; delay slot / target
        .half 0x0a01        ; jrge +2 bytes
        .half 0x0b02        ; jrge.d +4 bytes
        .half 0x0000
        .half 0x0c01        ; jrlt +2 bytes
        .half 0x0d02        ; jrlt.d +4 bytes
        .half 0x0000
        .half 0x0e01        ; jrle +2 bytes
        .half 0x0f02        ; jrle.d +4 bytes
        .half 0x0000
        .half 0x1001        ; jrugt +2 bytes
        .half 0x1102        ; jrugt.d +4 bytes
        .half 0x0000
        .half 0x1201        ; jruge +2 bytes
        .half 0x1302        ; jruge.d +4 bytes
        .half 0x0000
        .half 0x1401        ; jrult +2 bytes
        .half 0x1502        ; jrult.d +4 bytes
        .half 0x0000
        .half 0x1601        ; jrule +2 bytes
        .half 0x1702        ; jrule.d +4 bytes
        .half 0x0000
        .half 0x1801        ; jreq +2 bytes
        .half 0x1902        ; jreq.d +4 bytes
        .half 0x0000
        .half 0x1a01        ; jrne +2 bytes
        .half 0x1b02        ; jrne.d +4 bytes
        .half 0x0000

        .half 0x0040        ; slp
