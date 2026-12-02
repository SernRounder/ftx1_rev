    .section .text.fxp_hooks,"ax"
    .equ stock_power_report, 0x1b49c
    .global fxp_main_command_hook
fxp_main_command_hook:
    bsr.a _fxp_main_command
    bra.a stock_e8_return

    .global fxp_main_status_hook
fxp_main_status_hook:
    mov.l 36[r0],r1
    cmp #0xffee401d,r1            /* 0x20 builder */
    beq.b 1f
    cmp #0xffed7999,r1            /* 0x60 setup builder */
    beq.b 1f
    cmp #0xffedcc3d,r1            /* common header copy */
    bne.b 2f
    mov.l 40[r0],r1
    cmp #0xffee4074,r1            /* 0x62 builder */
    beq.b 1f
    cmp #0xffee43e6,r1            /* alternate 0x62 builder */
    beq.b 1f
2:
    movu.w 16[r0],r1              /* displaced zero store */
    mov.l #0x1b47c,r14
    mov.l #0,r15
    mov.b r15,[r14,r1]
    rts
1:
    pushm r2-r5
    mov.l #0x50f4,r1
    movu.b [r1],r1
    and #1,r1
    push.l r1
    bsr.a _fxp_main_telem_byte
    mov.l #stock_power_report,r3
    mov.b r1,[r3]
    pop r1
    mov.l #0x3f870,r5
    movu.b 15[r5],r2               /* ui_state + FXP_LINK_MODE_TAG */
    bset #7,r2
    or r2,r1
    mov.b r1,1[r3]
    bsr.w _fxp_main_rf_state
    mov.l #0x3f870,r5
    movu.b 12[r5],r3               /* phase */
    cmp #1,r3
    bne.s 1f
    cmp r3,r1
    stnz #2,r1                     /* active and not keyed: PENDING */
    bra.b 3f
1:
    or r1,r3
    bne.b 2f
    push.l r5
    bsr.w _fxp_main_tx_mode
    pop r5
    cmp #0,r1
    mov.l #0,r1
    bne.s 3f
2:
    mov.l #3,r1
3:
    movu.b 13[r5],r3               /* token */
    bset #7,r3
    or r3,r1
    mov.w [r5],r3
    btst #9,r3                     /* 512-tick heartbeat */
    bmne #5,r1
    mov.l #0x1b485,r3
    mov.b r1,[r3]
    popm r2-r5
    rts

    .global fxp_main_voice_status_hook
fxp_main_voice_status_hook:
    mov.l #0x3f87c,r1
    movu.b [r1],r1
    sub #1,r1
    beq.s 1f
    movu.b [r14,r15],r1
    shll #4,r1
1:
    rts

    .global _fxp_main_rf_state
_fxp_main_rf_state:
    mov.l #0x17b54,r14             /* TX_REASON */
    movu.b [r14],r2
    mov.l #3,r1                    /* FXP_LINK_BUSY */
    cmp #0,r2
    beq.s 2f
    cmp #10,r2                     /* VOICE_REASON */
    bne.b 4f
2:
    mov.l #0x822d62,r14            /* TX_ACCEPTED */
    movu.b [r14],r3
    mov.l #0x801324,r14            /* TX_SEQUENCE */
    movu.b [r14],r4
    mov.l #0x8c02b,r14             /* SEND_A_PORT */
    movu.b [r14],r14
    and #8,r14                     /* SEND_A */
    mov.l #2,r1                    /* FXP_LINK_PENDING */
    cmp #0,r2
    beq.b 3f
    cmp #3,r4                      /* TX_SEQUENCE_ON */
    bne.b 4f
    shlr #3,r14
    and r3,r14
    beq.b 4f
    mov.l #1,r1                    /* FXP_LINK_KEYED */
    rts
3:
    or r14,r3
    bne.s 4f
    cmp #8,r4                      /* TX_SEQUENCE_RX */
    bne.s 4f
    mov.l #0,r1                    /* FXP_LINK_IDLE */
4:
    rts

    .section .c2_text,"ax"
    .global fxp_custom_key_by_id_hook
fxp_custom_key_by_id_hook:
    cmp #0xee,r1
    bne.b 1f
    mov.l #_fxp_custom_key_plugins,r1
    rts
1:
    cmp #224,r1
    bra.a _sq9pd_key_by_id_fb

    .global fxp_custom_key_by_code_hook
fxp_custom_key_by_code_hook:
    cmp #0x0596,r1
    bne.b 1f
    mov.l #_fxp_custom_key_plugins,r1
    rts
1:
    cmp #0x58b,r1
    bra.a _sq9pd_key_by_code_fb

    .global fxp_custom_softkey_enable_hook
fxp_custom_softkey_enable_hook:
    movu.b r1,r1
    cmp #0xee,r1
    beq.b 1f
    bra.a _sq9pd_softkey_enable
1:
    mov.l #0x84c6,r14
    movu.b [r14],r14
    mov.l #0,r1
    cmp #0,r14
    stz #1,r1
    rts

    .global fxp_custom_softkey_fmt_hook
fxp_custom_softkey_fmt_hook:
    cmp #0xee,r1
    beq.b 1f
    cmp #224,r1
    bra.a _sq9pd_softkey_fmt_fb
1:
    mov.l #0x84c6,r14
    movu.b [r14],r14
    cmp #0,r14
    beq.b 2f
    mov.l 20[r0],r14
    mov.b #0,[r14]
    mov.l 24[r0],r1
    mov.l #0,r2
    mov.l #11,r3
    sstr.b
    mov.l #1,r1
    rtsd #32
2:
    bra.a _sq9pd_softkey_fmt_e9

    .global _fxp_main_telem_byte
_fxp_main_telem_byte:
    mov.l #0x3f870,r14
    mov.b 15[r14],r2
    and #6,r2
    cmp #2,r2
    bne.b 1f
    /* During active RF TX (TX_REASON != 0), interleave live PO (101..126),
     * live SWR (0xA0..0xBF), and SET power (0..100) at ~50 ms cadence so
     * plugins always show both PO and SWR regardless of front-panel meter. */
    mov.l #0x17b54,r3
    movu.b [r3],r3
    cmp #0,r3
    beq.b 7f
    mov.l [r14],r2
    shlr #9,r2
    and #3,r2
    cmp #3,r2
    beq.b 1f
    cmp #1,r2
    beq.b 8f
    /* Live PO meter: r1 = spa_present (0/1) on entry */
    mov.l #_stock_meter_po,r14
    cmp #0,r1
    beq.b 9f
    mov.l #_stock_meter_po_spa,r14
9:
    jsr r14
    movu.b r1,r1
    mul #26,r1
    shlr #8,r1
    min #25,r1
    add #101,r1
    rts
8:
    /* Live SWR meter during TX (channel 1 -> 0xA0..0xBF) */
    push.l r6
    mov.l #1,r6
    cmp #0,r1
    beq.b 5f
    mov.l #_stock_meter_swr_spa,r14
    bra.b 4f
7:
    mov.l [r14],r2
    btst #10,r2
    bne.b 2f
1:
    bsr.a _stock_tx_power
    and #0x7f,r1
    rts
2:
    push.l r6
    shlr #11,r2
    and #3,r2
    mov.l r2,r6
    cmp #2,r6
    bne.b 3f
    mov.l #0x505b,r14
    movu.b [r14],r1
    shlr #1,r1
    bra.b 6f
3:
    mov.l #_stock_meter_alc,r14
    cmp #0,r6
    beq.b 4f
    cmp #0,r1
    beq.b 5f
    mov.l #_stock_meter_swr_spa,r14
    cmp #1,r6
    beq.b 4f
    mov.l #_stock_meter_vdd_spa,r14
    bra.b 4f
5:
    mov.l #_stock_meter_swr,r14
    cmp #1,r6
    beq.b 4f
    mov.l #_stock_meter_vdd,r14
4:
    jsr r14
    movu.b r1,r1
    shlr #3,r1
6:
    min #31,r1
    shll #5,r6
    or r6,r1
    or #0x80,r1
    rtsd #4,r6-r6
