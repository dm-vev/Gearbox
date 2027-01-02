/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   SimulatorSdl2Frontend.hpp
 *
 * Interactive resizable SDL2 frontend presenting the full-parity `HostOsRuntime`
 * 320x240 RGB565 framebuffer with nearest-neighbor scaling, exact touch mapping,
 * mouse/keyboard shortcuts, clipboard paste, screenshots, and in-place reboot.
 */

#pragma once

#include <cstdint>

#include "gbx/Simulator/HostOsRuntime.hpp"

namespace gbx::simulator
{

/// @brief Runs the interactive SDL2 desktop window against a booted `HostOsRuntime`.
/// @return Process exit code (`0` on clean exit, non-zero on SDL2 init error).
[[nodiscard]] int RunSdl2HostFrontend(HostOsRuntime& os, std::uint8_t scale) noexcept;

} // namespace gbx::simulator
