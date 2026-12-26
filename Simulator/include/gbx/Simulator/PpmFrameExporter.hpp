/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: GbxHostSystemRuntime
 * File:   PpmFrameExporter.hpp
 *
 * Exports RGB565 simulator framebuffers to binary P6 PPM images and computes
 * deterministic CRC-32 golden frame hashes for regression verification.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Status.hpp"

namespace gbx::simulator
{

/// @brief Stateless RGB565 framebuffer exporter and golden CRC-32 hasher.
class PpmFrameExporter
{
public:
    /// @brief Computes a deterministic CRC-32 over raw RGB565 pixel words.
    [[nodiscard]] static std::uint32_t
    ComputeGoldenCrc32(std::span<const std::uint16_t> pixels) noexcept;

    /// @brief Writes an RGB565 framebuffer to a binary P6 PPM file on the host.
    [[nodiscard]] static foundation::Status WritePpmFile(std::string_view filePath,
                                                         std::uint16_t width, std::uint16_t height,
                                                         std::span<const std::uint16_t> pixels,
                                                         std::size_t stridePixels) noexcept;
};

} // namespace gbx::simulator
