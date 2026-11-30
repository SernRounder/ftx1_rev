ENTRY(fxp_plugin_entry)

MEMORY
{
  /* Elastic up to 384 KiB WB-cached executable slot @ 0x60100000 via L2 page tables. */
  FXP_RAM (rwx) : ORIGIN = 0x60100000, LENGTH = 384K
}

PHDRS
{
  text PT_LOAD FLAGS(7);
}

SECTIONS
{
  .text : ALIGN(4) {
    KEEP(*(.fxp_entry))
    *(.text .text.*)
    *(.rodata .rodata.*)
    . = ALIGN(4);
  } > FXP_RAM :text

  .data : ALIGN(4) {
    *(.data .data.*)
    . = ALIGN(4);
  } > FXP_RAM :text

  .bss (NOLOAD) : ALIGN(4) {
    __bss_start = .;
    *(.bss .bss.*)
    *(COMMON)
    . = ALIGN(4);
    __bss_end = .;
  } > FXP_RAM :text

  __fxp_bss_size = __bss_end - __bss_start;
  ASSERT((__bss_end - ORIGIN(FXP_RAM)) <= LENGTH(FXP_RAM),
         "FXP plugin image + BSS exceeds 384 KiB max elastic slot budget")

  /DISCARD/ : {
    *(.fxp_ui*)
    *(.ARM.exidx*)
    *(.ARM.extab*)
    *(.comment)
    *(.ARM.attributes)
  }
}
