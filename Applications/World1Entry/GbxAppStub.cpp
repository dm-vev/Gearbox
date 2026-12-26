/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   GbxAppStub.cpp
 *
 * Minimal World1 `.gbx` application entry-point stub used for link/ABI smoke
 * validation. Performs no allocation and returns 0 for ABI v1 or newer.
 */

#include <cstdint>

/// World1 entry point invoked by the kernel image loader with the active ABI version.
extern "C" std::int32_t gbx_app_main(std::uint32_t abiVersion) noexcept
{
    if (abiVersion >= 1U)
    {
        return 0;
    }

    return -1;
}
