/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   BootStartup.hpp
 *
 * UB-free freestanding C++20 startup helpers for clearing .bss and invoking
 * .init_array constructors before the runtime environment is active. Must only
 * run once on the boot CPU before interrupts or secondary cores start.
 */

#pragma once

#include <cstdint>

#include "gbx/Bootloader/BootTypes.hpp"

extern "C"
{
    extern gbx::bootloader::u32 _bss_start;
    extern gbx::bootloader::u32 _bss_end;
    extern void (*_init_array_start[])();
    extern void (*_init_array_end[])();
}

namespace gbx::bootloader::esp32s3::startup
{

// Linker symbols are converted to uintptr_t before range comparison to avoid
// UB pointer relational comparisons across distinct extern objects.
// Disable loop-to-memset distribution so GCC never emits a libc call before
// the runtime environment is ready.
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((noinline, optimize("no-tree-loop-distribute-patterns")))
#endif
/// Zeroes the word-aligned `.bss` region via volatile 32-bit stores.
inline void
ZeroBss() noexcept
{
    const uintptr_t startAddr = reinterpret_cast<uintptr_t>(&_bss_start);
    const uintptr_t endAddr = reinterpret_cast<uintptr_t>(&_bss_end);
    for (uintptr_t addr = startAddr; addr < endAddr; addr += sizeof(u32))
    {
        *reinterpret_cast<volatile u32*>(addr) = 0;
    }
}

/// Runs all non-null static constructors registered in `.init_array`.
inline void RunConstructors() noexcept
{
    const uintptr_t startAddr = reinterpret_cast<uintptr_t>(&_init_array_start);
    const uintptr_t endAddr = reinterpret_cast<uintptr_t>(&_init_array_end);
    using InitFn = void (*)();
    for (uintptr_t addr = startAddr; addr < endAddr; addr += sizeof(InitFn))
    {
        const auto fn = *reinterpret_cast<const InitFn*>(addr);
        if (fn != nullptr)
        {
            fn();
        }
    }
}

} // namespace gbx::bootloader::esp32s3::startup
