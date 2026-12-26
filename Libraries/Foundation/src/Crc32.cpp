/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   Crc32.cpp
 *
 * Implementation of IEEE 802.3 CRC-32 helpers delegating to `crc32_ieee()`.
 */

#include "gbx/Foundation/Crc32.hpp"

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::foundation
{

std::uint32_t Crc32::Update(std::uint32_t state, std::span<const std::uint8_t> data) noexcept
{
    if (data.empty())
    {
        return state;
    }
    return ~crc32_ieee(data.data(), data.size(), state);
}

std::uint32_t Crc32::Compute(std::span<const std::uint8_t> data) noexcept
{
    return Finalize(Update(kInitialSeed, data));
}

} // namespace gbx::foundation
