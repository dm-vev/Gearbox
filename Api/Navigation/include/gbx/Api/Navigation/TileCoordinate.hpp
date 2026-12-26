/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNavigation
 * File:   TileCoordinate.hpp
 *
 * Layer 2 GNSS positioning, GPX tracks, projections, and map-tile API header for tile coordinate.
 * Primary types: SubTilePixelOffset, TileCoordinate, GlobalMapPixel, DefaultHasher.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>

#include "gbx/Api/Navigation/GeoCoordinate.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Hash.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::navigation {

inline constexpr std::uint8_t kMinMapZoomLevel = 0U;
inline constexpr std::uint8_t kMaxMapZoomLevel = 18U;
inline constexpr std::uint16_t kStandardTilePixels = 256U;

// Sub-tile pixel offset `(0..255, 0..255)` inside a `256 x 256` slippy-map tile.
struct SubTilePixelOffset {
  std::uint8_t pixel_x{0U};
  std::uint8_t pixel_y{0U};

  [[nodiscard]] constexpr auto operator<=>(const SubTilePixelOffset&) const noexcept = default;
};

// Slippy-map `z / x / y` tile coordinate (`zoom 0..18`, `0 <= x, y < 2^zoom`) with quadtree
// traversal and 64-bit Morton Z-order spatial index packing for `.gbmap` single-file archives.
struct TileCoordinate {
  std::uint8_t zoom{0U};
  std::uint32_t tile_x{0U};
  std::uint32_t tile_y{0U};

  [[nodiscard]] static constexpr std::uint32_t tiles_per_axis_for_zoom(
      std::uint8_t zoom_level) noexcept {
    return (zoom_level <= kMaxMapZoomLevel) ? (1U << zoom_level) : 0U;
  }

  [[nodiscard]] constexpr std::uint32_t tiles_per_axis() const noexcept {
    return tiles_per_axis_for_zoom(zoom);
  }

  [[nodiscard]] constexpr bool is_valid() const noexcept {
    if (zoom > kMaxMapZoomLevel) {
      return false;
    }
    const std::uint32_t limit = 1U << zoom;
    return tile_x < limit && tile_y < limit;
  }

  // Parent quadtree tile at `zoom - 1` (`kNullOpt` at root `zoom == 0`).
  [[nodiscard]] foundation::Optional<TileCoordinate> parent() const noexcept {
    if (!is_valid() || zoom == 0U) {
      return foundation::kNullOpt;
    }
    return TileCoordinate{
        static_cast<std::uint8_t>(zoom - 1U),
        tile_x >> 1U,
        tile_y >> 1U,
    };
  }

  // Ancestor quadtree tile at `ancestor_zoom <= zoom`.
  [[nodiscard]] foundation::Optional<TileCoordinate> ancestor_at_zoom(
      std::uint8_t ancestor_zoom) const noexcept {
    if (!is_valid() || ancestor_zoom > zoom) {
      return foundation::kNullOpt;
    }
    const std::uint8_t shift = static_cast<std::uint8_t>(zoom - ancestor_zoom);
    return TileCoordinate{
        ancestor_zoom,
        tile_x >> shift,
        tile_y >> shift,
    };
  }

  // Four child tiles `{NW, NE, SW, SE}` at `zoom + 1`.
  [[nodiscard]] foundation::Expected<std::array<TileCoordinate, 4>> children() const noexcept {
    if (!is_valid() || zoom >= kMaxMapZoomLevel) {
      return foundation::unexpected(make_navigation_status(NavigationError::ZoomLevelOutOfRange));
    }
    const auto child_z = static_cast<std::uint8_t>(zoom + 1U);
    const std::uint32_t base_x = tile_x << 1U;
    const std::uint32_t base_y = tile_y << 1U;
    return std::array<TileCoordinate, 4>{
        TileCoordinate{child_z, base_x, base_y},
        TileCoordinate{child_z, base_x + 1U, base_y},
        TileCoordinate{child_z, base_x, base_y + 1U},
        TileCoordinate{child_z, base_x + 1U, base_y + 1U},
    };
  }

  // Neighbor tile offset by `(delta_x, delta_y)` wrapping `tile_x` horizontally across the
  // antimeridian and returning `kNullOpt` when `tile_y` steps beyond the polar `[0, 2^zoom)` cap.
  [[nodiscard]] foundation::Optional<TileCoordinate> neighbor_wrapped(
      std::int32_t delta_x, std::int32_t delta_y) const noexcept {
    if (!is_valid()) {
      return foundation::kNullOpt;
    }
    const auto axis_len = static_cast<std::int64_t>(1ULL << zoom);
    const std::int64_t ny = static_cast<std::int64_t>(tile_y) + delta_y;
    if (ny < 0LL || ny >= axis_len) {
      return foundation::kNullOpt;
    }
    std::int64_t nx = (static_cast<std::int64_t>(tile_x) + delta_x) % axis_len;
    if (nx < 0LL) {
      nx += axis_len;
    }
    return TileCoordinate{
        zoom,
        static_cast<std::uint32_t>(nx),
        static_cast<std::uint32_t>(ny),
    };
  }

  // Packs `(zoom, morton_interleave(tile_x, tile_y))` into a unique 64-bit sorted archive key:
  //   bits [63:56] : zoom level (`0..18`)
  //   bits [35:0]  : 36-bit Morton Z-order interleaved `(x, y)` bits for 2D SD block locality!
  [[nodiscard]] constexpr std::uint64_t to_packed_quadkey_u64() const noexcept {
    std::uint64_t morton = 0ULL;
    for (std::uint8_t bit = 0U; bit < zoom && bit <= kMaxMapZoomLevel; ++bit) {
      const std::uint64_t xb = (static_cast<std::uint64_t>(tile_x) >> bit) & 1ULL;
      const std::uint64_t yb = (static_cast<std::uint64_t>(tile_y) >> bit) & 1ULL;
      morton |= (xb << (2U * bit)) | (yb << (2U * bit + 1U));
    }
    return (static_cast<std::uint64_t>(zoom) << 56U) | morton;
  }

  [[nodiscard]] static constexpr bool try_unpack_quadkey_u64(
      std::uint64_t packed_key, TileCoordinate& out_tile) noexcept {
    const auto z = static_cast<std::uint8_t>((packed_key >> 56U) & 0xFFULL);
    if (z > kMaxMapZoomLevel) {
      return false;
    }
    const std::uint64_t upper_unused =
        (packed_key >> (2U * z)) & ((1ULL << (56U - 2U * z)) - 1ULL);
    if (upper_unused != 0ULL) {
      return false;
    }
    std::uint32_t x = 0U;
    std::uint32_t y = 0U;
    for (std::uint8_t bit = 0U; bit < z; ++bit) {
      x |= static_cast<std::uint32_t>(((packed_key >> (2U * bit)) & 1ULL) << bit);
      y |= static_cast<std::uint32_t>(((packed_key >> (2U * bit + 1U)) & 1ULL) << bit);
    }
    out_tile = TileCoordinate{z, x, y};
    return true;
  }

  [[nodiscard]] static foundation::Optional<TileCoordinate> from_packed_quadkey_u64(
      std::uint64_t packed_key) noexcept {
    TileCoordinate decoded{};
    if (!try_unpack_quadkey_u64(packed_key, decoded)) {
      return foundation::kNullOpt;
    }
    return decoded;
  }

  [[nodiscard]] constexpr auto operator<=>(const TileCoordinate&) const noexcept = default;
};

// Global Web Mercator pixel coordinate in `[0, 256 * 2^zoom)` decomposing losslessly into
// `TileCoordinate` + `SubTilePixelOffset`.
struct GlobalMapPixel {
  std::uint8_t zoom{0U};
  std::uint32_t pixel_x{0U};
  std::uint32_t pixel_y{0U};

  [[nodiscard]] static constexpr std::uint32_t world_size_pixels(std::uint8_t zoom_level) noexcept {
    return (zoom_level <= kMaxMapZoomLevel)
               ? (static_cast<std::uint32_t>(kStandardTilePixels) << zoom_level)
               : 0U;
  }

  [[nodiscard]] constexpr TileCoordinate tile() const noexcept {
    return TileCoordinate{zoom, pixel_x >> 8U, pixel_y >> 8U};
  }

  [[nodiscard]] constexpr SubTilePixelOffset sub_tile_offset() const noexcept {
    return SubTilePixelOffset{
        static_cast<std::uint8_t>(pixel_x & 0xFFU),
        static_cast<std::uint8_t>(pixel_y & 0xFFU),
    };
  }

  [[nodiscard]] static constexpr GlobalMapPixel from_tile_offset(
      TileCoordinate tile_coord, SubTilePixelOffset sub_offset = {}) noexcept {
    return GlobalMapPixel{
        tile_coord.zoom,
        (tile_coord.tile_x << 8U) | static_cast<std::uint32_t>(sub_offset.pixel_x),
        (tile_coord.tile_y << 8U) | static_cast<std::uint32_t>(sub_offset.pixel_y),
    };
  }

  [[nodiscard]] constexpr auto operator<=>(const GlobalMapPixel&) const noexcept = default;
};

static_assert(TileCoordinate{12U, 2475U, 1280U}.is_valid());
static_assert([]() constexpr {
  TileCoordinate unpacked{};
  const bool ok = TileCoordinate::try_unpack_quadkey_u64(
      TileCoordinate{14U, 9901U, 5123U}.to_packed_quadkey_u64(), unpacked);
  return ok && (unpacked == TileCoordinate{14U, 9901U, 5123U});
}());

}  // namespace gbx::api::navigation

namespace gbx::foundation {

template <>
struct DefaultHasher<gbx::api::navigation::TileCoordinate> {
  static constexpr std::uint64_t hash(const gbx::api::navigation::TileCoordinate& key) noexcept {
    return hash_u64(key.to_packed_quadkey_u64());
  }
};

}  // namespace gbx::foundation
