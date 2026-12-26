/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   BoardConfig.hpp
 *
 * Compile-time board identity strings, PSRAM budget, and watchdog timeout
 * constants for the ESP32-S3 target. Zero runtime state or allocation.
 */

#pragma once

#include <string_view>

#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3::board
{

/// USB/display vendor string reported by the bootloader.
inline constexpr std::string_view kBoardVendorName = "Gearbox6";
/// Board product name reported by USB descriptors and recovery UI.
inline constexpr std::string_view kBoardProductName = "T-Deck Plus";
/// Human-readable hardware banner line for recovery diagnostics.
inline constexpr std::string_view kBoardHardwareLabel = "Hardware: LilyGO T-Deck Plus";
/// Nominal external PSRAM capacity expected on the board (bytes).
inline constexpr usize kBoardNominalPsramBytes = 8u * 1024u * 1024u;
/// Default boot-stage watchdog timeout before recovery/reset (milliseconds).
inline constexpr u32 kBootWatchdogTimeoutMs = 15000u;

} // namespace gbx::bootloader::esp32s3::board
