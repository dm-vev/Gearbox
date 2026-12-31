/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiGraphics
 * File:   QrCodeEncoder.hpp
 *
 * Compact freestanding ISO/IEC 18004 QR Code encoder (Byte mode, ECC Level L,
 * Versions 1..5: 21x21..37x37 modules, up to 106 UTF-8 bytes) with zero heap
 * allocation, plus a crisp black-on-white RGB565 renderer helper.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Graphics/Rgb565Canvas.hpp"

namespace gbx::api::graphics
{

/// @brief Compact bit-packed QR module matrix (up to Version 5: 37x37 = 1369 bits).
struct QrMatrix
{
    static constexpr std::uint8_t kMaxSize = 37U;
    static constexpr std::size_t kBitBytes = 172U;

    std::array<std::uint8_t, kBitBytes> bits{};
    std::uint8_t size{0U};
    std::uint8_t version{0U};

    [[nodiscard]] bool GetModule(std::uint8_t x, std::uint8_t y) const noexcept
    {
        if (x >= size || y >= size)
        {
            return false;
        }
        const std::size_t idx = (static_cast<std::size_t>(y) * size) + x;
        return ((bits[idx >> 3U] >> (idx & 7U)) & 1U) != 0U;
    }

    void SetModule(std::uint8_t x, std::uint8_t y, bool dark) noexcept
    {
        if (x >= size || y >= size)
        {
            return;
        }
        const std::size_t idx = (static_cast<std::size_t>(y) * size) + x;
        const auto mask = static_cast<std::uint8_t>(1U << (idx & 7U));
        if (dark)
        {
            bits[idx >> 3U] = static_cast<std::uint8_t>(bits[idx >> 3U] | mask);
        }
        else
        {
            bits[idx >> 3U] = static_cast<std::uint8_t>(bits[idx >> 3U] & ~mask);
        }
    }

    void Clear(std::uint8_t newVersion) noexcept
    {
        bits.fill(0U);
        version = newVersion;
        size = static_cast<std::uint8_t>(17U + (4U * newVersion));
    }

    [[nodiscard]] std::uint8_t Size() const noexcept { return size; }
    [[nodiscard]] std::uint8_t Version() const noexcept { return version; }
    [[nodiscard]] bool Empty() const noexcept { return size == 0U; }
};

/// @brief Zero-heap ISO/IEC 18004 Byte-mode ECC-L QR encoder (Versions 1..5).
class QrCodeEncoder
{
public:
    static constexpr std::size_t kMaxPayloadBytes = 106U;

    /// @brief Encodes @p text (1..106 bytes) into @p out using Byte mode ECC Level L.
    [[nodiscard]] static bool Encode(std::string_view text, QrMatrix& out) noexcept;

    /// @brief Renders @p qr onto @p canvas with solid white quiet zone and black modules.
    static void Draw(Rgb565Canvas& canvas, const QrMatrix& qr, std::int32_t x, std::int32_t y,
                     std::int32_t scalePx, std::int32_t quietModules = 4) noexcept;
};

} // namespace gbx::api::graphics
