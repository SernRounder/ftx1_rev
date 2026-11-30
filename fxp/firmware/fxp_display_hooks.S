.syntax unified
.arm
.fpu neon

/* Metadata signature word at TAIL base (0x606C2FC0) */
.section .fxp_meta,"a",%progbits
.global fxp_display_entry
fxp_display_entry:
    .word 0x32505846 /* "FXP2" */

/* Vector table at TAIL + 0x80 (0x606C3040): must match HOOKS list order in build_fxp_display.py */
.section .fxp_vectors,"ax",%progbits
.global vector_func_menu_tile
vector_func_menu_tile:
    b func_menu_tile
.global vector_fxp_touch
vector_fxp_touch:
    b fxp_touch
.global vector_fxp_panel_hit
vector_fxp_panel_hit:
    b fxp_panel_hit
.global vector_fxp_ui_loop_hook
vector_fxp_ui_loop_hook:
    b fxp_ui_loop_hook
.global vector_fxp_pre_swap
vector_fxp_pre_swap:
    b fxp_pre_swap
.global vector_fxp_key_send_hook
vector_fxp_key_send_hook:
    b fxp_key_send_hook
.global vector_fxp_enc_hook
vector_fxp_enc_hook:
    b fxp_enc_hook
.global vector_fxp_audio_capture
vector_fxp_audio_capture:
    b fxp_audio_capture
.global vector_fxp_dma_tx_source
vector_fxp_dma_tx_source:
    b fxp_dma_tx_source
.global vector_fxp_dma_tx_done
vector_fxp_dma_tx_done:
    b fxp_dma_tx_done
.global vector_fxp_uart_readback
vector_fxp_uart_readback:
    b fxp_uart_readback
.global vector_fxp_heap_hook
vector_fxp_heap_hook:
    b fxp_heap_hook
.global vector_fxp_pool_hook
vector_fxp_pool_hook:
    b fxp_pool_hook
.global vector_fxp_fb_get
vector_fxp_fb_get:
    b fxp_fb_get

/* Stage 1 (in 10,970 B HOLE @ 0x6052C670): custom label & VFPv3-D32 NEON trampoline */
.section .fxp_custom_label,"ax",%progbits
.global fxp_custom_label
.type fxp_custom_label,%function
fxp_custom_label:
    cmp r12, #8
    ldrls r1, .Lcustom_table
    ldrls r1, [r1, r12, lsl #2]
    bxls lr
    cmp r4, #0xee
    adreq r1, .Lplugins_label
    bxeq lr
    ldr r1, [r0, r4, lsl #2]
    bx lr
.Lcustom_table:
    .word 0x6041f3cc
.Lplugins_label:
    .asciz "PLUGINS"
    .align 2
.size fxp_custom_label, .-fxp_custom_label

.section .text.fxp_hooks,"ax",%progbits
.global func_menu_tile
.type func_menu_tile,%function
func_menu_tile:
    add r0, r0, r2, lsl #1
    mov r2, #1600
    mla r0, r1, r2, r0
    movw r3, #0xffff
    mov r1, #50
1:
    cmp r1, #49
    subhs r2, r1, #48
    movlo r2, #0
    cmp r1, #2
    rsbls r2, r1, #3
    add r12, r0, r2, lsl #1
    rsb r2, r2, #55
    lsl r2, r2, #1
2:
    strh r3, [r12], #2
    subs r2, r2, #1
    bne 2b
    add r0, r0, #1600
    subs r1, r1, #1
    bne 1b
    bx lr
.size func_menu_tile, .-func_menu_tile

.section .fxp_stage1,"ax",%progbits

/* Safe NEON/VFPv3-D32 wrapper: preserves CPACR/FPEXC/FPSCR/d0-d31 across calls */
.global fxp_vfp_call
.type fxp_vfp_call,%function
fxp_vfp_call:
    push {r4-r10, lr}
    mov r8, r0
    mov r9, r1
    mrc p15, 0, r4, c1, c0, 2
    orr r3, r4, #0x00f00000
    mcr p15, 0, r3, c1, c0, 2
    isb
    mrc p15, 0, r3, c1, c0, 2
    tst r3, #0x00f00000
    beq 1f
    vmrs r5, fpexc
    mov r3, #0x40000000
    vmsr fpexc, r3
    vmrs r6, fpscr
    vpush {d0-d15}
    vpush {d16-d31}
    mov r3, #0
    vmsr fpscr, r3
    mov r0, r9
    blx r8
    vpop {d16-d31}
    vpop {d0-d15}
    vmsr fpscr, r6
    vmsr fpexc, r5
    mcr p15, 0, r4, c1, c0, 2
    isb
    pop {r4-r10, pc}
1:
    mov r0, r9
    blx r8
    pop {r4-r10, pc}
.size fxp_vfp_call, .-fxp_vfp_call

/* Hook trampolines in TAIL */
.section .text.fxp_hooks,"ax",%progbits

.global fxp_touch
.type fxp_touch,%function
fxp_touch:
    push {r0-r3, r12, lr}
    bl fxp_on_hw_touch
    cmp r0, #0
    pop {r0-r3, r12, lr}
    movne r0, #0
    bxne lr
    push {r4-r10, lr}
    ldr pc, =0x604232e4
.size fxp_touch, .-fxp_touch

.global fxp_ui_loop_hook
.type fxp_ui_loop_hook,%function
fxp_ui_loop_hook:
    push {r0-r3, r12, lr}
    mov r0, r6
    bl fxp_ui_worker
    cmp r0, #0
    pop {r0-r3, r12, lr}
    bxeq lr
    mov r0, #16
    ldr r12, =0x6047b8d4
    blx r12
    ldr pc, =0x6044372c
.size fxp_ui_loop_hook, .-fxp_ui_loop_hook

.global fxp_fb_get
.type fxp_fb_get,%function
fxp_fb_get:
    push {r1, r2, r12}
    ldr r12, =0x607bf000
    ldr r1, [r12]
    ldr r2, =0x46585032
    cmp r1, r2
    bne 1f
    ldrb r1, [r12, #4]
    cmp r1, #0
    beq 1f
    pop {r1, r2, r12}
    cmp r0, #5
    ldrlo r0, =0x602ee000
    movhs r0, #0
    bx lr
1:
    pop {r1, r2, r12}
    cmp r0, #5
    ldr pc, =0x604448bc
.size fxp_fb_get, .-fxp_fb_get

.global fxp_sq9pd_swr_service
.type fxp_sq9pd_swr_service,%function
fxp_sq9pd_swr_service:
    push {r4, lr}
    ldr r12, =0x6048f115
    blx r12
    pop {r4, pc}
.size fxp_sq9pd_swr_service, .-fxp_sq9pd_swr_service

/* Reusable custom-stack ARM task trampoline: r0 = slot index (0..3) from NORTi sta_tsk */
.global fxp_v2_task_entry
.type fxp_v2_task_entry,%function
fxp_v2_task_entry:
    push {r4, r5, lr}
    sub sp, sp, #8
    mov r4, r0
    mov r1, sp
    bl fxp_v2_task_prepare
    cmp r0, #0
    beq 1f
    mov r5, sp
    ldr r0, [r5]
    bic r0, r0, #7
    mov sp, r0
    ldr r0, =fxp_v2_task_run
    mov r1, r4
    bl fxp_vfp_call
    mov sp, r5
1:
    mov r0, r4
    bl fxp_v2_task_finish
    add sp, sp, #8
    pop {r4, r5, lr}
    ldr pc, =0x60479894
.size fxp_v2_task_entry, .-fxp_v2_task_entry

.global fxp_key_send_hook
.type fxp_key_send_hook,%function
fxp_key_send_hook:
    push {r0-r3, r12, lr}
    bl fxp_on_hw_key
    cmp r0, #0
    pop {r0-r3, r12, lr}
    bxne lr
    push {r4-r7, lr}
    ldr pc, =0x604128b4
.size fxp_key_send_hook, .-fxp_key_send_hook

.global fxp_enc_hook
.type fxp_enc_hook,%function
fxp_enc_hook:
    push {r0-r3, r12, lr}
    bl fxp_on_hw_enc
    cmp r0, #0
    pop {r0-r3, r12, lr}
    movne r1, #0
    strbne r1, [r0, #1]
    bxne lr
    push {r3, r4, r5, lr}
    ldr pc, =0x60414eb4
.size fxp_enc_hook, .-fxp_enc_hook

.global fxp_dma_tx_source
.type fxp_dma_tx_source,%function
fxp_dma_tx_source:
    push {r1-r4, r12, lr}
    bl fxp_radio_dma_source
    pop {r1-r4, r12, lr}
    str r0, [r6, #0xc0]
    ldr pc, =0x604452b8
.size fxp_dma_tx_source, .-fxp_dma_tx_source

.global fxp_dma_tx_done
.type fxp_dma_tx_done,%function
fxp_dma_tx_done:
    str r0, [r1]
    push {r0-r3, r12, lr}
    bl fxp_radio_dma_done
    pop {r0-r3, r12, lr}
    bx lr
.size fxp_dma_tx_done, .-fxp_dma_tx_done

.global fxp_uart_readback
.type fxp_uart_readback,%function
fxp_uart_readback:
    push {r0-r5, r12, lr}
    mov r0, r1
    mov r1, r2
    bl fxp_on_uart_packet
    pop {r0-r5, r12, lr}
    ldr pc, =0x604c965c
.size fxp_uart_readback, .-fxp_uart_readback

/* Clamp NORTi kernel heap below 0x607b8000 (0xD8000 B from 0x606e0000), reserving 32 KiB SRAM */
.global fxp_heap_hook
.type fxp_heap_hook,%function
fxp_heap_hook:
    push {r12, lr}
    ldr r12, =0x606e0000
    cmp r4, r12
    bne 1f
    cmp r0, #0xd8000
    movhi r0, #0xd8000
1:
    str r0, [r4, #4]
    pop {r12, lr}
    ldr pc, =0x6047c44c
.size fxp_heap_hook, .-fxp_heap_hook

/* Clamp NORTi app_pool high limit below 0x607b8000 on pool init (0x6045fd48) */
.global fxp_pool_hook
.type fxp_pool_hook,%function
fxp_pool_hook:
    ldr r2, =0x607b8000
    sub r2, r2, r1
    ldr pc, =0x6047703c
.size fxp_pool_hook, .-fxp_pool_hook
