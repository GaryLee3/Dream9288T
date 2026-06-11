OUTPUT_ARCH(c33)
ENTRY(BOOT)

SECTIONS
{
  . = 0x00c00000;
  .text : { *(.text*) }
}
