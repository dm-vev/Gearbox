/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   GbtTileReader.hpp
 *
 * OSM `.gbt` offline SD tile reader and LRU pixel cache backed by a caller/arena
 * span, implementing the exact `MapOverlayData::readTileRow` callback signature.
 *
 * Invariants:
 *   - Pure Layer 3 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Zero static `.bss` tile buffers; cache slots are carved strictly from `cacheArena`.
 *   - Verifies `"GBXT"` magic, version, dimensions, and IEEE CRC32 before caching.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Navigation/GbtTileContract.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::navigation_service
{

/// @brief Portable callback reading a `.gbt` tile file into a scratch buffer.
struct GbtTileFileLoader
{
    void* context{nullptr};
    foundation::Expected<std::size_t> (*loadTileFile)(void* ctx, std::uint8_t zoom,
                                                      std::uint32_t tileX, std::uint32_t tileY,
                                                      std::span<std::uint8_t> dst) noexcept {
        nullptr};
};

/// @brief Compact `.gbt` decoder + caller-arena LRU cache serving `MapOverlayData::readTileRow`.
class GbtTileReader
{
public:
    static constexpr std::size_t kMaxCacheSlots = 8U;

    GbtTileReader() noexcept = default;

    /// @brief Configures tile dimension and carves LRU cache slots from `cacheArena`.
    /// @param cacheArena    Caller/PSRAM span holding `slotCount * tileSizePx^2 * 2` bytes.
    /// @param payloadScratch Scratch span for reading compressed `.gbt` file payloads.
    /// @param tileSizePx    Square tile edge in pixels (e.g., 64, 128, or 256).
    /// @param slotCount     Desired LRU cache slots (`1..kMaxCacheSlots`).
    [[nodiscard]] foundation::Status Initialize(std::span<std::uint8_t> cacheArena,
                                                std::span<std::uint8_t> payloadScratch,
                                                std::uint16_t tileSizePx, std::size_t slotCount,
                                                GbtTileFileLoader loader) noexcept;

    /// @brief Static callback matching `api::user_interface::tree::MapOverlayData::readTileRow`.
    [[nodiscard]] static bool ReadTileRowCallback(const void* ctx, std::uint8_t zoom,
                                                  std::int32_t worldX, std::int32_t worldY,
                                                  std::uint16_t* dst, std::int32_t w) noexcept;

    /// @brief Instance row reader returning false on missing/corrupt tiles for baked fallback.
    [[nodiscard]] bool ReadTileRow(std::uint8_t zoom, std::int32_t worldX, std::int32_t worldY,
                                   std::uint16_t* dst, std::int32_t w) const noexcept;

    /// @brief Encodes a 24-byte `.gbt` header matching the decoded descriptor.
    static void
    EncodeHeader(const api::navigation::GbtTileHeader& header,
                 std::span<std::uint8_t, api::navigation::kGbtHeaderBytes> out) noexcept;

    /// @brief Parses and validates a 24-byte `.gbt` header.
    [[nodiscard]] static foundation::Expected<api::navigation::GbtTileHeader>
    ParseHeader(std::span<const std::uint8_t> bytes) noexcept;

    /// @brief Clears all cached tiles and resets LRU access ticks.
    void InvalidateCache() noexcept;

    [[nodiscard]] api::navigation::GbtTileCacheStats Stats() const noexcept { return m_stats; }
    [[nodiscard]] std::uint16_t TileSizePx() const noexcept { return m_tileSizePx; }
    [[nodiscard]] std::size_t SlotCapacity() const noexcept { return m_slotCount; }

private:
    struct CacheSlot
    {
        std::uint8_t zoom{0U};
        std::uint32_t tileX{0U};
        std::uint32_t tileY{0U};
        std::uint64_t lastUsedTick{0ULL};
        std::uint16_t* pixels{nullptr};
        bool valid{false};
    };

    [[nodiscard]] const CacheSlot* FindOrLoadTile(std::uint8_t zoom, std::uint32_t tileX,
                                                  std::uint32_t tileY) const noexcept;
    [[nodiscard]] std::size_t SelectVictimSlot(bool& foundEmpty) const noexcept;
    [[nodiscard]] bool DecodePayload(const api::navigation::GbtTileHeader& hdr,
                                     std::span<const std::uint8_t> payload,
                                     std::uint16_t* outPixels) const noexcept;

    mutable std::array<CacheSlot, kMaxCacheSlots> m_slots{};
    std::span<std::uint8_t> m_payloadScratch{};
    GbtTileFileLoader m_loader{};
    std::uint16_t m_tileSizePx{0U};
    std::size_t m_slotCount{0U};
    mutable std::uint64_t m_tickCounter{0ULL};
    mutable api::navigation::GbtTileCacheStats m_stats{};
};

} // namespace gbx::environment::navigation_service
