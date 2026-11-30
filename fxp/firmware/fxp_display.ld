ENTRY(fxp_display_entry)

MEMORY
{
  HOLE (rwx) : ORIGIN = 0x6052C670, LENGTH = 10970
  /* Stock DISPLAY startup copies payload up to 0x606D0000 (exclusive). */
  TAIL (rwx) : ORIGIN = 0x606C2FC0, LENGTH = 0xD040
}

SECTIONS
{
  .stage1 : {
    KEEP(*(.fxp_custom_label))
    *(.fxp_stage1*)
    *(.rodata.fxp_font8x14*)
    *fxp_gfx.o(.text* .rodata*)
    *fxp_dsp.o(.text.fxp_dsp_fast_*)
    *fxp_display.o(.rodata*)
    . = ALIGN(4);
  } > HOLE

  .payload : {
    KEEP(*(.fxp_meta))
    /* Vector table must reside at TAIL + 0x80 for merge_display.py tile verification. */
    . = ORIGIN(TAIL) + 0x80;
    KEEP(*(.fxp_vectors))
    KEEP(*(.fxp_hooks))
    *(.text* .rodata* .data*)
    . = ALIGN(4);
  } > TAIL

  .unexpected_bss (NOLOAD) : { *(.bss*) *(COMMON) } > TAIL
  ASSERT(SIZEOF(.unexpected_bss) == 0, "DISPLAY payload must not have BSS")
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.ARM.attributes) }
}
