OUTPUT_ARCH(c33)
ENTRY(_start)

SECTIONS
{
  . = 0x00c00000;
  .text : { *(.text*) }
}
