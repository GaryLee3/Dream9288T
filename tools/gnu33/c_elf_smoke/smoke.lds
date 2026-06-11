OUTPUT_ARCH(c33)
ENTRY(_start)

SECTIONS
{
  . = 0x00c00000;
  .text : {
    *(.text.start*)
    *(.text*)
    *(.rodata*)
  }

  . = 0x00002000;
  .data : {
    *(.data*)
    *(.sdata*)
  }
  .bss : {
    *(.bss*)
    *(.sbss*)
    *(COMMON)
  }
}
