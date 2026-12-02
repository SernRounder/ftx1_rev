ENTRY(_fxp_main_timer)

_stock_timer_tick         = 0xffea5030;
_stock_beep               = 0xffea65fd;
_stock_playback_jobs      = 0xfff576bd;
_stock_playback_other_jobs = 0xfff576c0;
_stock_e8                 = 0xffed6966;
_stock_tx_power           = 0xffec89f4;
_stock_tx_allowed         = 0xffec7edc;
_stock_select_vfo         = 0xffec6639;
_stock_vfo_mode           = 0xffec670f;
stock_e8_return           = 0xffed60f0;
_stock_swr_prepare        = 0xffeff418;

/* Stock MAIN CAT engine + DISPLAY-link enqueue (unified ASCII CAT RPC) */
_stock_cat_dispatch       = 0xffea9c5a;
_stock_disp_enqueue       = 0xffed52b9;
_stock_meter_alc          = 0xfff283d5;
_stock_meter_po           = 0xfff283e4;
_stock_meter_po_spa       = 0xfff3f15e;
_stock_meter_swr          = 0xfff2838c;
_stock_meter_swr_spa      = 0xfff3f19e;
_stock_meter_vdd          = 0xfff283b7;
_stock_meter_vdd_spa      = 0xfff3f17e;

/* sq9pd MAIN V01-13 dispatch, SWR & formatter targets */
_sq9pd_key_by_id_fb       = 0xfff0dc56;
_sq9pd_key_by_code_fb     = 0xfff0c816;
_sq9pd_softkey_enable     = 0xfff0e0b8;
_sq9pd_softkey_fmt_e9     = 0xfff0f6ca;
_sq9pd_softkey_fmt_fb     = 0xfff0e2ad;
_sq9pd_swr_can_open       = 0xfff0f556;
_sq9pd_swr_open_tail      = 0xfff0f5de;
_sq9pd_swr_start          = 0xfff84248;
_sq9pd_swr_stop           = 0xfff0d748;
_sq9pd_swr_exit           = 0xfff0e3f4;

MEMORY
{
  CODE (rx)    : ORIGIN = 0xfff87dc2, LENGTH = 0xfff88000 - 0xfff87dc2
  C4_CODE (rx) : ORIGIN = 0xfff7c45c, LENGTH = 0xfff7d4e4 - 0xfff7c45c
  C2_CODE (rx) : ORIGIN = 0xfff68ba0, LENGTH = 0xfff69165 - 0xfff68ba0
}

SECTIONS
{
  .payload : {
    *(.text*)
    *(P P.*)
  } > CODE
  .c2 : {
    *(.c2_text*)
    *(.c2_rodata*)
    *(.rodata*)
    *(C C.*)
    . = ALIGN(4);
  } > C2_CODE
  .c4 : { *(.c4_text*) } > C4_CODE
  .unexpected : { *(.data*) *(.bss*) *(COMMON) } > CODE
  ASSERT(SIZEOF(.unexpected) == 0, "MAIN payload has uninitialized storage")
  /DISCARD/ : { *(.comment) *(.note*) }
}
