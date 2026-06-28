	.org 0x0000
	.short 0x0004 ; reset vector address
	.short 0x00c0
	.org 0x0004
;//--------------------------------------------------------------------------
;// BCU & IO configuration registers initialize
;//--------------------------------------------------------------------------
	xld.w %r8, 0x402d9 ;// r8 -- Port 2 address
	xld.w %r9, 0x48133 ;// r9 -- Internal / External Access;
	xld.w %r10, 0x300022 ;// r10 -- P51 data address
	xld.w %r11, 0x200000 ;// r11 -- area 5 start address
	ld.w %r0, 0x02
	ld.b [%r9], %r0 ;// [0x48133] = 0x02 (Internal Access)

;//select P24, P25 as output
	xld.w %r0, 0x30
	ext 0x01
	ld.b [%r8], %r0 ;// [0x0402da] = 0x30

;//select P51 data is high
	ld.w %r1, 0x02
	ld.b [%r10], %r1 ;// [0x300022] = 0x02

;//select P51 as output
	ext 0x01
	ld.b [%r10], %r1 ;// [0x300023] = 0x02

;//select P34, P35 function as NAND flash I/F function
	ld.w %r0, 0x05
	ext 0x25
	ld.b [%r10], %r0 ;// [0x300047] = 0x05

;//select P51 function as GPIO
	ld.w %r1, 0x04
	ext 0x28
	ld.b [%r10], %r1 ;// [0x30004a] = 0x04

;//select NAND flash as area 5
	xld.w %r0, 0x80
	ext 0xde
	ld.b [%r10], %r0 ;// [0x300100] = 0x80

;//--------------------------------------------------------------------------
;// NAND flash reading
;//--------------------------------------------------------------------------
	ld.w %r0, 0x0 ;// IRAM 0x0 address
	ld.w %r1, 0x02 ;// %r1 used to make CE5 high
	xld.w %r2, 0x30
	ld.w %r4, 0x10
	xld.w %r5, 0x20
	xld.w %r9, 0xff

;//--------------------------------------------------------------------------
;// sent reset command to NAND flash
;//--------------------------------------------------------------------------
	ld.w %r7, 0x01 ;// when r7=1, CLE command=30h, no use, read 2 pages
		       ;// when r7=0, 30h command use, read 2pages
read_2_page:
	ld.w %r6, 0x01
start_reset:
	ld.w %r0, 0x0
	ld.b [%r8], %r4 ;// set CLE high
	ld.b [%r10], %r0 ;// set CE5 low
	ld.h [%r11], %r9 ;// sent reset command to NAND flash
	ld.b [%r8], %r0 ;// set CLE low

	xld.w %r12, 0x2500
delay_500us:
	sub %r12, 0x01
	jrne delay_500us

	ld.b [%r10], %r1 ;// set CE5 high

;//--------------------------------------------------------------------------
;// start to read 256 bytes from NAND flash
;//--------------------------------------------------------------------------
	ld.b [%r8], %r4 ;// set CLE high
	ld.b [%r10], %r0 ;// set CE5 low
	ld.h [%r11], %r0 ;// sent read command to NAND flash
	ld.b [%r8], %r0 ;// set CLE low3212-0170

	ld.b [%r8], %r5 ;// set ALE high
	ld.h [%r11], %r0 ;// sent read address 0
	nop
	ld.h [%r11], %r6 ;// sent read address 1 (page address)
	nop
	ld.h [%r11], %r0 ;// sent read address 2
	nop
	ld.h [%r11], %r0 ;// sent read address 3
	nop
	ld.b [%r8], %r0 ;// set ALE low
	cmp %r7, 0x01
	jreq skip_30h
	ld.b [%r8], %r4 ;// set CLE high
	ld.h [%r11], %r2 ;// send read command 30h to NAND flash
	ld.b [%r8], %r0 ;// set CLE low
skip_30h:
;// wait at least 25 us
	xld.w %r12, 0x250
delay_25us:
	sub %r12, 0x01
	jrne delay_25us

	ld.w %r15, 0xf ;// total 15 group
read_one_page:
	ld.w %r14, 0x0
	ld.w %r12, 0x10 ;// one group contains 16 + 1 bytes
data_transfer:
	ld.ub %r13, [%r11] ;// read data from NAND flash
	add %r14, %r13 ;// calculate checksum
	ld.b [%r0]+, %r13
	sub %r12, 0x01
	jrne data_transfer
	not %r14, %r14 ;// SUM Invert
	ld.ub %r14, %r14 ;// mask MSB
	ld.ub %r13, [%r11] ;// read checksum in NAND flash
	cmp %r13, %r14
	jrne check_error
	sub %r15, 0x01
	jrne read_one_page
	ld.b [%r10], %r1 ;// set CE5 high
	ld.w %r0, 0x0 ;// jump to 0x0
	jp.d %r0 ;// check ok, jump to 0x0
	nop
check_error:
	ld.b [%r10], %r1 ;// set CE5 high
	sub %r6, 0x01 ;// set page address as "0"
	jreq start_reset
	nop
	sub %r7, 0x01 ;// Error: use 30h command to read
	jreq read_2_page
	xld.w %r3, 0xc000E6 ;// flash_booting address
	ld.w %r0, 0x0
	ld.w %r1, 0x8
load_code:
	ld.uh %r2, [%r3]+
	ld.h [%r0]+, %r2
	sub %r1, 0x01 ;// %r1=8
	jrne load_code
	ld.w %r0, 0x0 ;// jump to 0x0
	jp.d %r0
	nop
;;---------------------------------------------------------------------------------------
;flash_booting:
	.org 0x00E6 ;// 0xc0de start from 7'h73 x2 =230(d)=E6(h)
	.short 0xc0de
	.short 0x34a0
	.short 0xc018
	.short 0xc000
	.short 0x6c00
	.short 0x3001
	.short 0x0781
	.short 0x0000

