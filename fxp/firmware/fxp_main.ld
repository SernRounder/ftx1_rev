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

/* Stock MAIN CAT & Meter functions */
_stock_cat_set_freq       = 0xffeb022d;
_stock_cat_set_split      = 0xffeb0794;
_stock_cat_set_mode       = 0xffeb2796;
_stock_cat_set_power      = 0xffeb4ac3;
_stock_cat_set_width      = 0xffeb5def;
_stock_cat_set_ks         = 0xffeb1947;
_stock_cat_km             = 0xffeb1407;
_stock_cat_ky             = 0xffeb1a6b;
_stock_cat_tx             = 0xffeb726d;
_stock_meter_alc          = 0xfff283d5;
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
  .unexpected : { *(.data*) *(.bss*) *(COMMON) } > CODE
  ASSERT(SIZEOF(.unexpected) == 0, "MAIN payload has uninitialized storage")
  /DISCARD/ : { *(.comment) *(.note*) }
}
