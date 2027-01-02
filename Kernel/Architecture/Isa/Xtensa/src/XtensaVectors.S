/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Architecture ISA (World0)
 * Module: GbxKernelArchitecture
 * File:   XtensaVectors.S
 *
 * Xtensa LX7 VECBASE-aligned exception and interrupt vector table in .iram0.text.
 * All vector entries and trap trampolines execute from internal IRAM so SPI
 * Flash cache suspension can never fault vector dispatch.
 * Zero FreeRTOS / ESP-IDF OS runtime dependencies.
 *
 * Safety invariants:
 *   - Windowed C++ handlers are only called after clearing PS.EXCM (with WOE=1,
 *     UM=1, and INTLEVEL masked) so nested register-window spills cannot trigger
 *     fatal Double Exceptions.
 *   - Before restoring context, PS.EXCM is re-asserted so interrupts remain
 *     masked until rfe/rfi atomically restores execution state and clears EXCM.
 *   - High-level IRQs (levels 2..5) save the ABI frame and extended registers and
 *     only clear enabled pending interrupt bits matching gbx_xtensa_level_masks[lvl].
 */
#if defined(__XTENSA__)

    .section .dram0.data, "aw"
    .align 4
    .global gbx_xtensa_level_masks
gbx_xtensa_level_masks:
    .long 0x00000000 /* level 0 (unused) */
    .long 0x000637FF
    .long 0x00380000
    .long 0x28C08800
    .long 0x53000000
    .long 0x84010000

    .section .iram0.text, "ax"
    .literal_position

/* Offsets matching GbxXtensaIsaRegisters (96 bytes total) */
.equ FRAME_PC,       0
.equ FRAME_PS,       4
.equ FRAME_SAR,      8
.equ FRAME_LBEG,     12
.equ FRAME_LEND,     16
.equ FRAME_LCOUNT,   20
.equ FRAME_EXCCAUSE, 24
.equ FRAME_EXCVADDR,    28
.equ FRAME_A0,          32
.equ FRAME_SIZE,        96
.equ FRAME_SAVE_GAP,    48 /* Preserve interrupted caller Base+Extra Save Areas [SP-48..SP-1] */
.equ FRAME_STACK_BYTES, 256
#include "XtensaExtendedFrame.inc"

/* PS bitfields: WOE=1 (1<<18), UM=1 (1<<5), EXCM=1 (1<<4) */
.equ PS_WOE_UM_MASK, 0x00040020
.equ PS_EXCM_BIT,    0x00000010

    .macro GBX_HIGH_IRQ_TRAMPOLINE lvl
    wsr.excsave\lvl a0
    addmi   a1, a1, -FRAME_STACK_BYTES
    s32i    a2, a1, FRAME_A0 + 8
    s32i    a3, a1, FRAME_A0 + 12
    rsr.epc\lvl a3
    s32i    a3, a1, FRAME_PC
    rsr.eps\lvl a3
    s32i    a3, a1, FRAME_PS
    rsr.excsave\lvl a3
    s32i    a3, a1, FRAME_A0
    movi    a2, \lvl
    j       .Lgbx_high_level_irq_common
    .endm

    .align 1024
    .global gbx_xtensa_vector_table
    .type   gbx_xtensa_vector_table, @function
gbx_xtensa_vector_table:

    /* 0x000: WindowOverflow4 */
    .org gbx_xtensa_vector_table + 0x000
    s32e    a0, a5, -16
    s32e    a1, a5, -12
    s32e    a2, a5, -8
    s32e    a3, a5, -4
    rfwo

    /* 0x040: WindowUnderflow4 */
    .org gbx_xtensa_vector_table + 0x040
    l32e    a0, a5, -16
    l32e    a1, a5, -12
    l32e    a2, a5, -8
    l32e    a3, a5, -4
    rfwu

    /* 0x080: WindowOverflow8 */
    .org gbx_xtensa_vector_table + 0x080
    s32e    a0, a9, -16
    l32e    a0, a1, -12
    s32e    a1, a9, -12
    s32e    a2, a9, -8
    s32e    a3, a9, -4
    s32e    a4, a0, -32
    s32e    a5, a0, -28
    s32e    a6, a0, -24
    s32e    a7, a0, -20
    rfwo

    /* 0x0C0: WindowUnderflow8 */
    .org gbx_xtensa_vector_table + 0x0C0
    l32e    a0, a9, -16
    l32e    a1, a9, -12
    l32e    a2, a9, -8
    l32e    a7, a1, -12
    l32e    a3, a9, -4
    l32e    a4, a7, -32
    l32e    a5, a7, -28
    l32e    a6, a7, -24
    l32e    a7, a7, -20
    rfwu

    /* 0x100: WindowOverflow12 */
    .org gbx_xtensa_vector_table + 0x100
    s32e    a0, a13, -16
    l32e    a0, a1, -12
    s32e    a1, a13, -12
    s32e    a2, a13, -8
    s32e    a3, a13, -4
    s32e    a4, a0, -48
    s32e    a5, a0, -44
    s32e    a6, a0, -40
    s32e    a7, a0, -36
    s32e    a8, a0, -32
    s32e    a9, a0, -28
    s32e    a10, a0, -24
    s32e    a11, a0, -20
    rfwo

    /* 0x140: WindowUnderflow12 */
    .org gbx_xtensa_vector_table + 0x140
    l32e    a0, a13, -16
    l32e    a1, a13, -12
    l32e    a2, a13, -8
    l32e    a11, a1, -12
    l32e    a3, a13, -4
    l32e    a4, a11, -48
    l32e    a5, a11, -44
    l32e    a6, a11, -40
    l32e    a7, a11, -36
    l32e    a8, a11, -32
    l32e    a9, a11, -28
    l32e    a10, a11, -24
    l32e    a11, a11, -20
    rfwu

    /* 0x180: Level2InterruptVector */
    .org gbx_xtensa_vector_table + 0x180
    GBX_HIGH_IRQ_TRAMPOLINE 2

    /* 0x1C0: Level3InterruptVector */
    .org gbx_xtensa_vector_table + 0x1C0
    GBX_HIGH_IRQ_TRAMPOLINE 3

    /* 0x200: Level4InterruptVector */
    .org gbx_xtensa_vector_table + 0x200
    GBX_HIGH_IRQ_TRAMPOLINE 4

    /* 0x240: Level5InterruptVector */
    .org gbx_xtensa_vector_table + 0x240
    GBX_HIGH_IRQ_TRAMPOLINE 5

    /* 0x280: DebugExceptionVector */
    .org gbx_xtensa_vector_table + 0x280
    rfi     6

    /* 0x2C0: NMIExceptionVector */
    .org gbx_xtensa_vector_table + 0x2C0
    rfi     7

    /* 0x300: KernelExceptionVector */
    .org gbx_xtensa_vector_table + 0x300
    wsr.excsave1 a0
    j       .Lgbx_common_exception_stub

    /* 0x340: UserExceptionVector */
    .org gbx_xtensa_vector_table + 0x340
    wsr.excsave1 a0
    j       .Lgbx_common_exception_stub

    /* 0x3C0: DoubleExceptionVector */
    .org gbx_xtensa_vector_table + 0x3C0
    wsr.depc a0
.Lgbx_double_halt:
    waiti   15
    j       .Lgbx_double_halt

    .macro GBX_SAVE_SHARED_REGS
    rsr.sar a3
    s32i    a3, a1, FRAME_SAR
    rsr.lbeg a3
    s32i    a3, a1, FRAME_LBEG
    rsr.lend a3
    s32i    a3, a1, FRAME_LEND
    rsr.lcount a3
    s32i    a3, a1, FRAME_LCOUNT
    s32i    a4, a1, FRAME_A0 + 16
    s32i    a5, a1, FRAME_A0 + 20
    s32i    a6, a1, FRAME_A0 + 24
    s32i    a7, a1, FRAME_A0 + 28
    s32i    a8, a1, FRAME_A0 + 32
    s32i    a9, a1, FRAME_A0 + 36
    s32i    a10, a1, FRAME_A0 + 40
    s32i    a11, a1, FRAME_A0 + 44
    s32i    a12, a1, FRAME_A0 + 48
    s32i    a13, a1, FRAME_A0 + 52
    s32i    a14, a1, FRAME_A0 + 56
    s32i    a15, a1, FRAME_A0 + 60
    GBX_SAVE_EXTENDED
    .endm

    .macro GBX_RESTORE_SHARED_REGS
    GBX_RESTORE_EXTENDED
    l32i    a3, a1, FRAME_SAR
    wsr.sar a3
    l32i    a3, a1, FRAME_LBEG
    wsr.lbeg a3
    l32i    a3, a1, FRAME_LEND
    wsr.lend a3
    l32i    a3, a1, FRAME_LCOUNT
    wsr.lcount a3
    l32i    a0, a1, FRAME_A0
    l32i    a2, a1, FRAME_A0 + 8
    l32i    a3, a1, FRAME_A0 + 12
    l32i    a4, a1, FRAME_A0 + 16
    l32i    a5, a1, FRAME_A0 + 20
    l32i    a6, a1, FRAME_A0 + 24
    l32i    a7, a1, FRAME_A0 + 28
    l32i    a8, a1, FRAME_A0 + 32
    l32i    a9, a1, FRAME_A0 + 36
    l32i    a10, a1, FRAME_A0 + 40
    l32i    a11, a1, FRAME_A0 + 44
    l32i    a12, a1, FRAME_A0 + 48
    l32i    a13, a1, FRAME_A0 + 52
    l32i    a14, a1, FRAME_A0 + 56
    l32i    a15, a1, FRAME_A0 + 60
    .endm

    .align 4
.Lgbx_common_exception_stub:
    addmi   a1, a1, -FRAME_STACK_BYTES
    s32i    a2, a1, FRAME_A0 + 8
    s32i    a3, a1, FRAME_A0 + 12
    rsr.exccause a2
    s32i    a2, a1, FRAME_EXCCAUSE
    rsr.excvaddr a3
    s32i    a3, a1, FRAME_EXCVADDR
    rsr.epc1 a3
    s32i    a3, a1, FRAME_PC
    rsr.ps  a3
    s32i    a3, a1, FRAME_PS
    rsr.excsave1 a3
    s32i    a3, a1, FRAME_A0
    GBX_SAVE_SHARED_REGS
    addmi   a3, a1, FRAME_STACK_BYTES
    s32i    a3, a1, FRAME_A0 + 4

    /* Hoist PS.EXCM=0 (WOE=1, UM=1) with INTLEVEL=5 masking Level 2..5 IRQs BEFORE
     * restoring a1 to S (interrupted SP) while the saved frame sits below S at [S-256..S-1].
     * WindowOverflow is an exception and still fires when PS.EXCM=0 regardless of INTLEVEL. */
    mov     a3, a2
    mov     a2, a1
    movi    a4, PS_WOE_UM_MASK | 5
    wsr.ps  a4
    rsync
    l32i    a1, a1, FRAME_A0 + 4
    call12  .Lgbx_spill_win1

    /* Keep maskable IRQs serialized until the frame has been selected. */
    movi    a0, 0x40000000
    mov     a1, a2
    movi    a4, PS_WOE_UM_MASK | 5
    wsr.ps  a4
    rsync

    beqi    a3, 4, .Lgbx_dispatch_irq1
    mov     a6, a1
    call4   gbx_xtensa_dispatch_exception
    j       .Lgbx_restore_exception_frame

    /* The first call12 must see the interrupted SP for older window spills. Move
     * below the saved context on entry, then reserve the ABI save area for each
     * call12. Windows +3,+6,+9,+12 and the a12 touch spill all 15 older windows
     * without overflowing the current stub window (0). */
    .align 4
.Lgbx_spill_win1:
    entry   a1, FRAME_STACK_BYTES + FRAME_SAVE_GAP
    call12  .Lgbx_spill_win2
    retw
    .align 4
.Lgbx_spill_win2:
    entry   a1, FRAME_SAVE_GAP
    call12  .Lgbx_spill_win3
    retw
    .align 4
.Lgbx_spill_win3:
    entry   a1, FRAME_SAVE_GAP
    call12  .Lgbx_spill_win4
    retw
    .align 4
.Lgbx_spill_win4:
    entry   a1, FRAME_SAVE_GAP
    movi    a12, 0
    retw

.Lgbx_dispatch_irq1:
    /* Keep a2 as the interrupted frame across call4. Each core owns its ISR stack. */
    rsr.prid a4
    extui   a4, a4, 13, 1
    movi    a5, gbx_xtensa_isr_top
    addx4   a4, a4, a5
    l32i    a4, a4, 0
    movnez  a1, a4, a4
    movi    a4, gbx_xtensa_level_masks + 4
    l32i    a4, a4, 0
    rsr.interrupt a6
    rsr.intenable a3
    and     a6, a6, a3
    and     a6, a6, a4
    wsr.intclear a6
    call4   gbx_xtensa_dispatch_level1_irq
    mov     a6, a2
    call4   gbx_xtensa_irq_return
    mov     a1, a6

.Lgbx_restore_exception_frame:
    /* Re-assert PS.EXCM=1 so interrupts remain masked until rfe restores PS atomically. */
    movi    a3, PS_WOE_UM_MASK | PS_EXCM_BIT | 1
    wsr.ps  a3
    rsync
    l32i    a3, a1, FRAME_PC
    wsr.epc1 a3
    l32i    a3, a1, FRAME_PS
    movi    a4, PS_EXCM_BIT
    or      a3, a3, a4
    wsr.ps  a3
    rsync
    GBX_RESTORE_SHARED_REGS
    l32i    a1, a1, FRAME_A0 + 4
    rfe

    .align 4
.Lgbx_high_level_irq_common:
    /* a2 holds interrupt level (2..5); EPC/EPS/A0 already saved in frame. */
    s32i    a2, a1, FRAME_EXCCAUSE
    movi    a3, 0
    s32i    a3, a1, FRAME_EXCVADDR
    GBX_SAVE_SHARED_REGS
    addmi   a3, a1, FRAME_STACK_BYTES
    s32i    a3, a1, FRAME_A0 + 4

    /* Hoist PS.EXCM=0 (WOE=1, UM=1) with INTLEVEL=5 masking Level 2..5 IRQs BEFORE
     * restoring a1 to S (interrupted SP), then spill all 15 older register windows. */
    mov     a2, a1
    movi    a4, PS_WOE_UM_MASK | 5
    wsr.ps  a4
    rsync
    l32i    a1, a1, FRAME_A0 + 4
    call12  .Lgbx_spill_win1

    /* All older windows are spilled; mark call4-safe, restore frame SP, and set INTLEVEL=lvl. */
    movi    a0, 0x40000000
    mov     a1, a2
    l32i    a2, a1, FRAME_EXCCAUSE
    movi    a3, PS_WOE_UM_MASK
    or      a3, a3, a2
    wsr.ps  a3
    rsync

    movi    a4, gbx_xtensa_level_masks
    addx4   a4, a2, a4
    l32i    a4, a4, 0
    rsr.interrupt a7
    rsr.intenable a3
    and     a7, a7, a3
    and     a7, a7, a4
    wsr.intclear a7
    mov     a6, a2
    call4   gbx_xtensa_dispatch_high_level_irq

    /* Re-assert PS.EXCM=1 before restoring context; rfi clears EXCM atomically. */
    l32i    a2, a1, FRAME_EXCCAUSE
    movi    a3, PS_WOE_UM_MASK | PS_EXCM_BIT
    or      a3, a3, a2
    wsr.ps  a3
    rsync
    beqi    a2, 2, .Lgbx_rfi2
    beqi    a2, 3, .Lgbx_rfi3
    beqi    a2, 4, .Lgbx_rfi4
    l32i    a3, a1, FRAME_PC
    wsr.epc5 a3
    l32i    a3, a1, FRAME_PS
    wsr.eps5 a3
    GBX_RESTORE_SHARED_REGS
    l32i    a1, a1, FRAME_A0 + 4
    rsync
    rfi     5
.Lgbx_rfi2:
    l32i    a3, a1, FRAME_PC
    wsr.epc2 a3
    l32i    a3, a1, FRAME_PS
    wsr.eps2 a3
    GBX_RESTORE_SHARED_REGS
    l32i    a1, a1, FRAME_A0 + 4
    rsync
    rfi     2
.Lgbx_rfi3:
    l32i    a3, a1, FRAME_PC
    wsr.epc3 a3
    l32i    a3, a1, FRAME_PS
    wsr.eps3 a3
    GBX_RESTORE_SHARED_REGS
    l32i    a1, a1, FRAME_A0 + 4
    rsync
    rfi     3
.Lgbx_rfi4:
    l32i    a3, a1, FRAME_PC
    wsr.epc4 a3
    l32i    a3, a1, FRAME_PS
    wsr.eps4 a3
    GBX_RESTORE_SHARED_REGS
    l32i    a1, a1, FRAME_A0 + 4
    rsync
    rfi     4

    .size gbx_xtensa_vector_table, . - gbx_xtensa_vector_table
#endif
