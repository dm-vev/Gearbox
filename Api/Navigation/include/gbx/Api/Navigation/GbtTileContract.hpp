/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNavigation
 * File:   GbtTileContract.hpp
 *
 * On-disk compact `.gbt` offline raster tile format contract and LRU tile-cache
 * telemetry structures shared by the navigation service and map renderers.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Little-endian fixed-size 24-byte header verified with CRC32 before decode.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace gbx::api::navigation
{

/// @brief 4-byte ASCII magic identifying a Gearbox6 offline tile file (`"GBXT"`).
inline constexpr std::array<std::uint8_t, 4U> kGbtMagic = {'G', 'B', 'X', 'T'};
/// @brief Current binary format version for `.gbt` tile headers.
inline constexpr std::uint8_t kGbtFormatVersion = 1U;
/// @brief Fixed size of the serialized `.gbt` binary tile header in bytes.
inline constexpr std::size_t kGbtHeaderBytes = 24U;

/// @brief Pixel payload compression mode stored inside a `.gbt` file.
enum class GbtTileEncoding : std::uint8_t
{
    RawRgb565 = 0U,      ///< Uncompressed row-major little-endian RGB565 pixels.
    Indexed8Raw = 1U,    ///< 256-entry (or fewer) RGB565 palette + raw 8-bit indices.
    Rgb565RunLength = 2U ///< Control-byte RLE of little-endian RGB565 pixel runs.
};

/// @brief Decoded header metadata for a single `.gbt` offline raster map tile.
struct GbtTileHeader
{
    std::uint8_t version{kGbtFormatVersion};              ///< Format version (`1`).
    GbtTileEncoding encoding{GbtTileEncoding::RawRgb565}; ///< Payload pixel encoding.
    std::uint8_t zoom{0U};                                ///< Slippy-map zoom level (`0..20`).
    std::uint8_t paletteCountMinusOne{0U};                ///< Palette size minus 1 for Indexed8.
    std::uint16_t widthPx{256U};                          ///< Tile width in pixels.
    std::uint16_t heightPx{256U};                         ///< Tile height in pixels.
    std::uint32_t tileX{0U};                              ///< Slippy-map X tile index.
    std::uint32_t tileY{0U};                              ///< Slippy-map Y tile index.
    std::uint32_t payloadBytes{0U}; ///< Encoded pixel payload length in bytes.
    std::uint32_t payloadCrc32{0U}; ///< IEEE CRC32 over the raw payload bytes.
};

/// @brief Runtime telemetry reported by the `.gbt` LRU tile cache.
struct GbtTileCacheStats
{
    std::uint32_t cacheHits{0U};    ///< Row reads satisfied directly from a warm cache slot.
    std::uint32_t cacheMisses{0U};  ///< Tile loads fetched from SD storage.
    std::uint32_t evictions{0U};    ///< Warm cache slots replaced under LRU pressure.
    std::uint32_t decodeErrors{0U}; ///< Files rejected due to bad magic, CRC32, or truncation.
    std::uint32_t activeSlots{0U};  ///< Currently occupied tile cache slots.
    std::uint32_t slotCapacity{0U}; ///< Total tile cache slots carved from the caller arena.
};

/// @brief Portable navigation fix sample emitted from a GNSS stream parser to Layer 3 brokers.
struct GnssBridgeFix
{
    std::int32_t latitudeE7{0};          ///< WGS-84 latitude in degrees * 1e7.
    std::int32_t longitudeE7{0};         ///< WGS-84 longitude in degrees * 1e7.
    std::int32_t altitudeMm{0};          ///< Mean-sea-level altitude in millimeters.
    std::uint32_t groundSpeedMmPerS{0U}; ///< Ground speed in mm/s.
    std::uint16_t headingDecideg{0U};    ///< Course over ground in 0.1 degree units (`0..3599`).
    std::uint16_t hdopHundredths{9999U}; ///< Horizontal dilution of precision * 100.
    std::int64_t utcUnixSeconds{0LL};    ///< Fix UTC epoch timestamp (0 if unavailable).
    std::uint64_t monotonicMs{0ULL};     ///< Local monotonic timestamp of fix receipt in ms.
    std::uint8_t satellitesUsed{0U};     ///< Active satellites used in position solution.
    std::uint8_t fixDimension{0U};       ///< 0 = none, 2 = 2D, 3 = 3D.
    bool valid{false};                   ///< True when fix satisfies receiver validity checks.
};

} // namespace gbx::api::navigation
