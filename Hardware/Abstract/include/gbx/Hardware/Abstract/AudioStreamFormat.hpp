/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Abstract
 * Module: GbxHardwareAbstract
 * File:   AudioStreamFormat.hpp
 *
 * Plain-data descriptor for uncompressed PCM audio streams shared between
 * capture and playback hardware interfaces. Header-only; zero allocation.
 */
#pragma once

#include <cstdint>

namespace gbx::hardware::abstract
{

/// @brief Uncompressed PCM stream format parameters.
struct PcmStreamFormat
{
    std::uint32_t sample_rate_hz{22'050U};
    std::uint8_t channels{1};
    std::uint8_t bits_per_sample{16};
};

} // namespace gbx::hardware::abstract
