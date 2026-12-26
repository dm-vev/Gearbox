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
 */
#if defined(__XTENSA__)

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
.equ FRAME_EXCVADDR, 28
.equ FRAME_A0,       32
.equ FRAME_SIZE,     96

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
    wsr.excsave2 a0
    movi    a0, 2
    j       .Lgbx_high_level_irq_stub

    /* 0x1C0: Level3InterruptVector */
    .org gbx_xtensa_vector_table + 0x1C0
    wsr.excsave3 a0
    movi    a0, 3
    j       .Lgbx_high_level_irq_stub

    /* 0x200: Level4InterruptVector */
    .org gbx_xtensa_vector_table + 0x200
    wsr.excsave4 a0
    movi    a0, 4
    j       .Lgbx_high_level_irq_stub

    /* 0x240: Level5InterruptVector */
    .org gbx_xtensa_vector_table + 0x240
    wsr.excsave5 a0
    movi    a0, 5
    j       .Lgbx_high_level_irq_stub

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

    .align 4
.Lgbx_common_exception_stub:
    addi    a1, a1, -FRAME_SIZE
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
    rsr.sar a3
    s32i    a3, a1, FRAME_SAR
    rsr.lbeg a3
    s32i    a3, a1, FRAME_LBEG
    rsr.lend a3
    s32i    a3, a1, FRAME_LEND
    rsr.lcount a3
    s32i    a3, a1, FRAME_LCOUNT
    rsr.excsave1 a3
    s32i    a3, a1, FRAME_A0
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
    addi    a3, a1, FRAME_SIZE
    s32i    a3, a1, FRAME_A0 + 4

    beqi    a2, 4, .Lgbx_dispatch_irq1
    mov     a6, a1
    call4   gbx_xtensa_dispatch_exception
    j       .Lgbx_restore_exception_frame

.Lgbx_dispatch_irq1:
    rsr.interrupt a6
    rsr.intenable a3
    and     a6, a6, a3
    wsr.intclear a6
    call4   gbx_xtensa_dispatch_level1_irq

.Lgbx_restore_exception_frame:
    l32i    a3, a1, FRAME_PC
    wsr.epc1 a3
    l32i    a3, a1, FRAME_PS
    wsr.ps  a3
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
    addi    a1, a1, FRAME_SIZE
    rsync
    rfe

    .align 4
.Lgbx_high_level_irq_stub:
    addi    a1, a1, -16
    s32i    a6, a1, 0
    s32i    a7, a1, 4
    s32i    a0, a1, 8
    mov     a6, a0
    rsr.interrupt a7
    wsr.intclear a7
    call4   gbx_xtensa_dispatch_high_level_irq
    l32i    a6, a1, 0
    l32i    a7, a1, 4
    l32i    a0, a1, 8
    addi    a1, a1, 16
    beqi    a0, 2, .Lgbx_rfi2
    beqi    a0, 3, .Lgbx_rfi3
    beqi    a0, 4, .Lgbx_rfi4
    rsr.excsave5 a0
    rfi     5
.Lgbx_rfi2:
    rsr.excsave2 a0
    rfi     2
.Lgbx_rfi3:
    rsr.excsave3 a0
    rfi     3
.Lgbx_rfi4:
    rsr.excsave4 a0
    rfi     4

    .size gbx_xtensa_vector_table, . - gbx_xtensa_vector_table
#endif
