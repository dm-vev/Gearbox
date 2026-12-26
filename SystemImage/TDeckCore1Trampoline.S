/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckCore1Trampoline.S
 *
 * Naked Xtensa LX7 APP_CPU (Core 1) boot trampoline residing in `.iram0.text`.
 *
 * Core 1 leaves ROM reset with uninitialized windowed-ABI state (`PS`,
 * `WINDOWBASE`, `WINDOWSTART`), stack pointer (`a1`), and `VECBASE`. Entering
 * a C++ function with an `entry a1, N` prologue directly would fault on first
 * window spill or interrupt. This stub establishes a valid windowed-ABI frame,
 * installs `&gbx_xtensa_vector_table`, synchronizes special registers, and
 * branches into `Core1KernelMain` via `call4`.
 */

#if defined(__XTENSA__)

    .section .iram0.text, "ax"
    .literal_position
    .align 4

/* PS = WOE(1<<18) | UM(1<<5) | INTLEVEL(15) = 0x0004002F (EXCM=0). */
.equ CORE1_INIT_PS, 0x0004002F

    .global gbx_core1_boot_trampoline
    .type   gbx_core1_boot_trampoline, @function
gbx_core1_boot_trampoline:
    /* Establish clean windowed ABI state with interrupts masked during init. */
    movi    a2, CORE1_INIT_PS
    wsr.ps  a2
    movi    a2, 0
    wsr.windowbase a2
    movi    a2, 1
    wsr.windowstart a2
    rsync

    /* Load Core 1 kernel stack top (16-byte aligned base for call4). */
    movi    a2, g_core1BootStackTop
    l32i    a1, a2, 0
    addi    a1, a1, -16

    /* Install shared 1024-byte-aligned exception/interrupt vector table. */
    movi    a2, gbx_xtensa_vector_table
    wsr.vecbase a2
    rsync

    /* Enter C++ Core 1 kernel main loop using valid windowed callx4 (cross-region). */
    movi    a2, Core1KernelMain
    callx4  a2

.Lgbx_core1_halt:
    waiti   15
    j       .Lgbx_core1_halt

    .size gbx_core1_boot_trampoline, . - gbx_core1_boot_trampoline

#endif
