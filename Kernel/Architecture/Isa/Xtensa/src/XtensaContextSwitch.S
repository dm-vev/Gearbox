/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Architecture ISA (World0)
 * Module: GbxKernelArchitecture
 * File:   XtensaContextSwitch.S
 *
 * Xtensa LX7 IRAM-resident register-window spill, context switch, VECBASE
 * accessors, IRQ mask helpers, core-ID reader, and Flash cache-suspend Core 1
 * parking loop. Zero FreeRTOS / ESP-IDF OS runtime dependencies.
 */
#if defined(__XTENSA__)

    .section .iram0.text, "ax"
    .literal_position

.equ CTX_PC,     0
.equ CTX_PS,     4
.equ CTX_SAR,    8
.equ CTX_LBEG,   12
.equ CTX_LEND,   16
.equ CTX_LCOUNT, 20
.equ CTX_A0,     32
.equ CTX_A1,     36

    .align 4
    .global gbx_xtensa_spill_windows
    .type   gbx_xtensa_spill_windows, @function
gbx_xtensa_spill_windows:
    entry   a1, 32
    call8   .Lgbx_spill_depth_1
    retw
.Lgbx_spill_depth_1:
    entry   a1, 32
    call8   .Lgbx_spill_depth_2
    retw
.Lgbx_spill_depth_2:
    entry   a1, 32
    retw
    .size gbx_xtensa_spill_windows, . - gbx_xtensa_spill_windows

    /* void gbx_xtensa_context_switch(GbxXtensaIsaRegisters* outgoing,
     *                                const GbxXtensaIsaRegisters* incoming)
     */
    .align 4
    .global gbx_xtensa_context_switch
    .type   gbx_xtensa_context_switch, @function
gbx_xtensa_context_switch:
    entry   a1, 32
    call8   gbx_xtensa_spill_windows

    beqz    a2, .Lgbx_load_incoming
    s32i    a0, a2, CTX_A0
    s32i    a1, a2, CTX_A1
    s32i    a0, a2, CTX_PC
    rsr.ps  a4
    s32i    a4, a2, CTX_PS
    rsr.sar a4
    s32i    a4, a2, CTX_SAR
    rsr.lbeg a4
    s32i    a4, a2, CTX_LBEG
    rsr.lend a4
    s32i    a4, a2, CTX_LEND
    rsr.lcount a4
    s32i    a4, a2, CTX_LCOUNT
    memw

.Lgbx_load_incoming:
    beqz    a3, .Lgbx_ctx_done
    l32i    a4, a3, CTX_PS
    wsr.ps  a4
    l32i    a4, a3, CTX_SAR
    wsr.sar a4
    l32i    a4, a3, CTX_LBEG
    wsr.lbeg a4
    l32i    a4, a3, CTX_LEND
    wsr.lend a4
    l32i    a4, a3, CTX_LCOUNT
    wsr.lcount a4
    l32i    a1, a3, CTX_A1
    l32i    a0, a3, CTX_PC
    rsync
.Lgbx_ctx_done:
    retw
    .size gbx_xtensa_context_switch, . - gbx_xtensa_context_switch

    .align 4
    .global gbx_xtensa_read_vecbase
    .type   gbx_xtensa_read_vecbase, @function
gbx_xtensa_read_vecbase:
    entry   a1, 16
    rsr.vecbase a2
    retw
    .size gbx_xtensa_read_vecbase, . - gbx_xtensa_read_vecbase

    .align 4
    .global gbx_xtensa_write_vecbase
    .type   gbx_xtensa_write_vecbase, @function
gbx_xtensa_write_vecbase:
    entry   a1, 16
    wsr.vecbase a2
    rsync
    retw
    .size gbx_xtensa_write_vecbase, . - gbx_xtensa_write_vecbase

    .align 4
    .global gbx_xtensa_disable_irqs
    .type   gbx_xtensa_disable_irqs, @function
gbx_xtensa_disable_irqs:
    entry   a1, 16
    rsil    a2, 15
    retw
    .size gbx_xtensa_disable_irqs, . - gbx_xtensa_disable_irqs

    .align 4
    .global gbx_xtensa_restore_irqs
    .type   gbx_xtensa_restore_irqs, @function
gbx_xtensa_restore_irqs:
    entry   a1, 16
    wsr.ps  a2
    rsync
    retw
    .size gbx_xtensa_restore_irqs, . - gbx_xtensa_restore_irqs

    .align 4
    .global gbx_xtensa_core_id
    .type   gbx_xtensa_core_id, @function
gbx_xtensa_core_id:
    entry   a1, 16
    rsr.prid a2
    extui   a2, a2, 13, 1
    retw
    .size gbx_xtensa_core_id, . - gbx_xtensa_core_id

    /* void gbx_xtensa_park_core_loop(volatile uint32_t* parkFlag,
     *                                volatile uint32_t* ackFlag)
     * Spins entirely in IRAM with IRQs masked so Core 0 can safely suspend SPI0/1 caches.
     */
    .align 4
    .global gbx_xtensa_park_core_loop
    .type   gbx_xtensa_park_core_loop, @function
gbx_xtensa_park_core_loop:
    entry   a1, 16
    rsil    a4, 15
    beqz    a3, .Lgbx_park_wait
    movi    a5, 1
    memw
    s32i    a5, a3, 0
    memw
.Lgbx_park_wait:
    beqz    a2, .Lgbx_park_release
.Lgbx_park_spin:
    memw
    l32i    a5, a2, 0
    bnez    a5, .Lgbx_park_spin
.Lgbx_park_release:
    beqz    a3, .Lgbx_park_exit
    movi    a5, 0
    memw
    s32i    a5, a3, 0
    memw
.Lgbx_park_exit:
    wsr.ps  a4
    rsync
    retw
    .size gbx_xtensa_park_core_loop, . - gbx_xtensa_park_core_loop
#endif
