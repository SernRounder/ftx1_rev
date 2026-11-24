ENTRY(ft8_mode_plugin)

SECTIONS
{
  .plugin MODE_SLOT_BASE : {
    KEEP(*(.ft8_mode_api))
    *(.ft8_vfp_text .ft8_clock_text .ft8_clock_rodata)
    *(.text* .rodata* .data* .bss*) *(COMMON)
    . = ALIGN(4);
  }
  ASSERT(SIZEOF(.plugin) <= MODE_SLOT_SIZE, "FT8 plugin exceeds the SD slot")
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) *(.ARM.attributes) }
}
