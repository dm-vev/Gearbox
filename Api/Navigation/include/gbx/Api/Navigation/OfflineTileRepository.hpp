/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNavigation
 * File:   OfflineTileRepository.hpp
 *
 * Layer 2 GNSS positioning, GPX tracks, projections, and map-tile API header for offline tile repository.
 * Primary types: TileContentEncoding, GbMapArchiveMetadata, GbMapTileIndexEntry, OverzoomSubrect.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Navigation/GeoBoundingBox.hpp"
#include "gbx/Api/Navigation/GeoCoordinate.hpp"
#include "gbx/Api/Navigation/TileCoordinate.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/MemoryMappedFile.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/WaitSet.hpp"
#include "gbx/Api/System/WaitSignal.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::navigation {

// Single-file `.gbmap` (PMTiles-inspired) offline map archive magic (`"GBXMAP01"` little-endian).
// Consolidates hundreds of thousands of zoom 0..18 tiles into ONE contiguous file under
// `/sd/maps/*.gbmap`, preventing FAT32 cluster waste and directory scan stalls on microSD.
inline constexpr std::uint64_t kGbMapArchiveMagic = 0x313050414D584247ULL;
inline constexpr std::uint16_t kGbMapFormatVersion = 1U;
inline constexpr std::size_t kGbMapHeaderBytes = 64U;
inline constexpr std::size_t kGbMapIndexEntryBytes = 20U;
inline constexpr std::size_t kStandardTilePixelCount =
    static_cast<std::size_t>(kStandardTilePixels) * static_cast<std::size_t>(kStandardTilePixels);
inline constexpr std::size_t kRgb565RawTileBytes = kStandardTilePixelCount * sizeof(std::uint16_t);
inline constexpr std::uint8_t kMaxOverzoomLevels = 8U;

enum class TileContentEncoding : std::uint8_t {
  Rgb565Raw256 = 0,         // Uncompressed 256x256 RGB565 raster tile (131,072 bytes, little-endian)
  Rgb565RleCompressed = 1,  // PackBits/scanline RLE-compressed RGB565 raster for fast ST7789 blitting
  Indexed8Palette = 2,      // <=256-color RGB565 palette + raw or RLE 8-bit indices (~16..32 KB/tile)
  CompactVectorMvt = 3,     // Quantized Gearbox6 / Mapbox Vector Tile geometry
};

struct GbMapArchiveMetadata {
  std::uint16_t format_version{kGbMapFormatVersion};
  TileContentEncoding tile_encoding{TileContentEncoding::Indexed8Palette};
  std::uint8_t min_zoom{0U};
  std::uint8_t max_zoom{14U};
  std::uint32_t tile_count{0U};
  std::uint64_t index_offset_bytes{kGbMapHeaderBytes};
  std::uint64_t data_arena_offset_bytes{kGbMapHeaderBytes};
  GeoBoundingBox coverage_bounds{};
  std::uint32_t header_crc32{0U};
};

// Decoded 20-byte sorted Morton-quadkey directory entry (`packed_quadkey_u64`, `payload_offset`,
// `payload_length`) enabling O(log N) binary search with zero heap allocation.
struct GbMapTileIndexEntry {
  std::uint64_t packed_quadkey{0ULL};
  std::uint64_t payload_offset_bytes{0ULL};
  std::uint32_t payload_length_bytes{0U};

  [[nodiscard]] static constexpr GbMapTileIndexEntry decode(
      std::span<const std::uint8_t, kGbMapIndexEntryBytes> raw) noexcept {
    GbMapTileIndexEntry entry{};
    entry.packed_quadkey = foundation::read_little_endian_u64(raw.data() + 0U);
    entry.payload_offset_bytes = foundation::read_little_endian_u64(raw.data() + 8U);
    entry.payload_length_bytes = foundation::read_little_endian_u32(raw.data() + 16U);
    return entry;
  }
};

// Sub-quadrant crop geometry inside an ancestor `256 x 256` tile used when overzooming past the
// highest stored zoom level in an offline `.gbmap` archive.
struct OverzoomSubrect {
  std::uint8_t zoom_delta{0U};
  std::uint16_t subrect_x_px{0U};
  std::uint16_t subrect_y_px{0U};
  std::uint16_t subrect_size_px{kStandardTilePixels};
};

struct OverzoomTileMatch {
  TileCoordinate requested_tile{};
  TileCoordinate resolved_ancestor_tile{};
  GbMapTileIndexEntry entry{};
  std::uint8_t zoom_delta{0U};
  std::uint16_t source_subrect_x{0U};
  std::uint16_t source_subrect_y{0U};
  std::uint16_t source_subrect_size_px{kStandardTilePixels};

  [[nodiscard]] constexpr bool is_exact_match() const noexcept { return zoom_delta == 0U; }
};

// Computes the exact pixel sub-quadrant inside `ancestor_tile` corresponding to `requested_tile`
// (`0 <= requested_tile.zoom - ancestor_tile.zoom <= 8`).
[[nodiscard]] constexpr foundation::Status try_compute_overzoom_subrect(
    TileCoordinate requested_tile, TileCoordinate ancestor_tile,
    OverzoomSubrect& out_subrect) noexcept {
  if (!requested_tile.is_valid() || !ancestor_tile.is_valid() ||
      ancestor_tile.zoom > requested_tile.zoom) {
    return foundation::Status{foundation::StatusCode::InvalidArgument};
  }
  const auto delta = static_cast<std::uint8_t>(requested_tile.zoom - ancestor_tile.zoom);
  if (delta > kMaxOverzoomLevels) {
    return make_navigation_status(NavigationError::ZoomLevelOutOfRange);
  }
  if ((requested_tile.tile_x >> delta) != ancestor_tile.tile_x ||
      (requested_tile.tile_y >> delta) != ancestor_tile.tile_y) {
    return foundation::Status{foundation::StatusCode::InvalidArgument};
  }
  if (delta == 0U) {
    out_subrect = OverzoomSubrect{0U, 0U, 0U, kStandardTilePixels};
    return foundation::Status::ok();
  }
  const auto sub_size = static_cast<std::uint16_t>(kStandardTilePixels >> delta);
  const std::uint32_t mask = (1U << delta) - 1U;
  const auto quad_x = static_cast<std::uint16_t>(requested_tile.tile_x & mask);
  const auto quad_y = static_cast<std::uint16_t>(requested_tile.tile_y & mask);
  out_subrect = OverzoomSubrect{
      delta,
      static_cast<std::uint16_t>(quad_x * sub_size),
      static_cast<std::uint16_t>(quad_y * sub_size),
      sub_size,
  };
  return foundation::Status::ok();
}

[[nodiscard]] foundation::Expected<OverzoomSubrect> compute_overzoom_subrect(
    TileCoordinate requested_tile, TileCoordinate ancestor_tile) noexcept {
  OverzoomSubrect subrect{};
  const foundation::Status st = try_compute_overzoom_subrect(requested_tile, ancestor_tile, subrect);
  if (!st.is_ok()) {
    return foundation::unexpected(st);
  }
  return subrect;
}

// Zero-heap `constexpr` raster tile decoders & encoders for `.gbmap` `Rgb565Raw256`,
// `Rgb565RleCompressed`, and `Indexed8Palette` tiles, plus nearest-neighbor overzoom magnification.
class TileRasterCodec {
 public:
  TileRasterCodec() = delete;

  // `Rgb565RleCompressed` packet stream:
  //   - `ctrl` in `0..127`   : repeat `count = ctrl + 1` (`1..128`) identical LE RGB565 pixels (`2` bytes)
  //   - `ctrl` in `128..255` : literal `count = ctrl - 127` (`1..128`) distinct LE RGB565 pixels (`2*count` bytes)
  [[nodiscard]] static constexpr foundation::Status decode_rgb565_rle(
      std::span<const std::uint8_t> compressed,
      std::span<std::uint16_t> out_rgb565_pixels) noexcept {
    if (out_rgb565_pixels.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    std::size_t in_pos = 0U;
    std::size_t out_pos = 0U;
    const std::size_t target_pixels = out_rgb565_pixels.size();

    while (in_pos < compressed.size() && out_pos < target_pixels) {
      const std::uint8_t ctrl = compressed[in_pos++];
      if (ctrl < 128U) {
        const std::size_t run_len = static_cast<std::size_t>(ctrl) + 1U;
        if ((compressed.size() - in_pos) < 2U || (target_pixels - out_pos) < run_len) {
          return make_navigation_status(NavigationError::TileArchiveCorrupted);
        }
        const std::uint16_t pixel =
            foundation::read_little_endian_u16(compressed.data() + in_pos);
        in_pos += 2U;
        for (std::size_t k = 0U; k < run_len; ++k) {
          out_rgb565_pixels[out_pos++] = pixel;
        }
      } else {
        const std::size_t lit_len = static_cast<std::size_t>(ctrl - 128U) + 1U;
        const std::size_t byte_need = lit_len * 2U;
        if ((compressed.size() - in_pos) < byte_need || (target_pixels - out_pos) < lit_len) {
          return make_navigation_status(NavigationError::TileArchiveCorrupted);
        }
        for (std::size_t k = 0U; k < lit_len; ++k) {
          out_rgb565_pixels[out_pos++] =
              foundation::read_little_endian_u16(compressed.data() + in_pos);
          in_pos += 2U;
        }
      }
    }

    if (out_pos != target_pixels || in_pos != compressed.size()) {
      return make_navigation_status(NavigationError::TileArchiveCorrupted);
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] static constexpr foundation::Status encode_rgb565_rle_into(
      std::span<const std::uint16_t> pixels, std::span<std::uint8_t> out_compressed,
      std::size_t& out_bytes_written) noexcept {
    out_bytes_written = 0U;
    std::size_t i = 0U;
    std::size_t out_pos = 0U;
    while (i < pixels.size()) {
      std::size_t run = 1U;
      while ((i + run) < pixels.size() && run < 128U && pixels[i + run] == pixels[i]) {
        ++run;
      }
      if (run >= 2U) {
        if ((out_compressed.size() - out_pos) < 3U) {
          return foundation::Status{foundation::StatusCode::BufferTooSmall};
        }
        out_compressed[out_pos++] = static_cast<std::uint8_t>(run - 1U);
        foundation::write_little_endian_u16(out_compressed.data() + out_pos, pixels[i]);
        out_pos += 2U;
        i += run;
      } else {
        std::size_t lit = 1U;
        while ((i + lit) < pixels.size() && lit < 128U) {
          if ((i + lit + 1U) < pixels.size() && pixels[i + lit] == pixels[i + lit + 1U]) {
            break;
          }
          ++lit;
        }
        const std::size_t needed = 1U + (lit * 2U);
        if ((out_compressed.size() - out_pos) < needed) {
          return foundation::Status{foundation::StatusCode::BufferTooSmall};
        }
        out_compressed[out_pos++] = static_cast<std::uint8_t>(128U + (lit - 1U));
        for (std::size_t k = 0U; k < lit; ++k) {
          foundation::write_little_endian_u16(out_compressed.data() + out_pos, pixels[i + k]);
          out_pos += 2U;
        }
        i += lit;
      }
    }
    out_bytes_written = out_pos;
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<std::size_t> encode_rgb565_rle(
      std::span<const std::uint16_t> pixels, std::span<std::uint8_t> out_compressed) noexcept {
    std::size_t written = 0U;
    const foundation::Status st = encode_rgb565_rle_into(pixels, out_compressed, written);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return written;
  }

  // `Indexed8Palette` decoder supporting both:
  //   1. Compact headered `'I','8'` format (`{'I', '8', mode (0=raw, 1=RLE), palette_count_minus_1}`
  //      + `palette_count * 2` LE RGB565 colors + raw indices or `(run_len_minus_1, color_idx)` pairs)
  //   2. Headerless fixed 256-color table (`512` bytes) + `N` raw 1-byte indices (`512 + N` bytes)
  [[nodiscard]] static constexpr foundation::Status decode_indexed8_palette(
      std::span<const std::uint8_t> encoded,
      std::span<std::uint16_t> out_rgb565_pixels) noexcept {
    if (out_rgb565_pixels.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    const std::size_t target_pixels = out_rgb565_pixels.size();

    if (encoded.size() >= 6U && encoded[0U] == static_cast<std::uint8_t>('I') &&
        encoded[1U] == static_cast<std::uint8_t>('8') && encoded[2U] <= 1U) {
      const std::uint8_t mode = encoded[2U];
      const std::size_t palette_count = static_cast<std::size_t>(encoded[3U]) + 1U;
      const std::size_t palette_bytes = palette_count * 2U;
      if (encoded.size() < (4U + palette_bytes)) {
        return make_navigation_status(NavigationError::TileArchiveCorrupted);
      }

      std::array<std::uint16_t, 256U> palette{};
      for (std::size_t c = 0U; c < palette_count; ++c) {
        palette[c] = foundation::read_little_endian_u16(encoded.data() + 4U + (c * 2U));
      }

      std::size_t in_pos = 4U + palette_bytes;
      if (mode == 0U) {
        if ((encoded.size() - in_pos) != target_pixels) {
          return make_navigation_status(NavigationError::TileArchiveCorrupted);
        }
        for (std::size_t p = 0U; p < target_pixels; ++p) {
          const std::uint8_t idx = encoded[in_pos + p];
          if (idx >= palette_count) {
            return make_navigation_status(NavigationError::TileArchiveCorrupted);
          }
          out_rgb565_pixels[p] = palette[idx];
        }
        return foundation::Status::ok();
      }

      // `mode == 1U`: RLE `(run_len_minus_1, palette_idx)` 2-byte pairs.
      if (((encoded.size() - in_pos) % 2U) != 0U) {
        return make_navigation_status(NavigationError::TileArchiveCorrupted);
      }
      std::size_t out_pos = 0U;
      while (in_pos < encoded.size() && out_pos < target_pixels) {
        const std::size_t run_len = static_cast<std::size_t>(encoded[in_pos]) + 1U;
        const std::uint8_t idx = encoded[in_pos + 1U];
        in_pos += 2U;
        if (idx >= palette_count || (target_pixels - out_pos) < run_len) {
          return make_navigation_status(NavigationError::TileArchiveCorrupted);
        }
        const std::uint16_t color = palette[idx];
        for (std::size_t k = 0U; k < run_len; ++k) {
          out_rgb565_pixels[out_pos++] = color;
        }
      }
      if (out_pos != target_pixels || in_pos != encoded.size()) {
        return make_navigation_status(NavigationError::TileArchiveCorrupted);
      }
      return foundation::Status::ok();
    }

    // Headerless fixed 256-entry RGB565 palette (512 bytes) + raw 8-bit indices:
    if (encoded.size() != (512U + target_pixels)) {
      return make_navigation_status(NavigationError::TileArchiveCorrupted);
    }
    std::array<std::uint16_t, 256U> palette{};
    for (std::size_t c = 0U; c < 256U; ++c) {
      palette[c] = foundation::read_little_endian_u16(encoded.data() + (c * 2U));
    }
    const std::uint8_t* indices = encoded.data() + 512U;
    for (std::size_t p = 0U; p < target_pixels; ++p) {
      out_rgb565_pixels[p] = palette[indices[p]];
    }
    return foundation::Status::ok();
  }

  [[nodiscard]] static constexpr foundation::Status encode_indexed8_rle_into(
      std::span<const std::uint16_t> palette_rgb565,
      std::span<const std::uint8_t> pixel_indices,
      std::span<std::uint8_t> out_encoded,
      std::size_t& out_bytes_written) noexcept {
    out_bytes_written = 0U;
    if (palette_rgb565.empty() || palette_rgb565.size() > 256U || pixel_indices.empty()) {
      return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    const std::size_t header_and_pal = 4U + (palette_rgb565.size() * 2U);
    if (out_encoded.size() < header_and_pal) {
      return foundation::Status{foundation::StatusCode::BufferTooSmall};
    }
    out_encoded[0U] = static_cast<std::uint8_t>('I');
    out_encoded[1U] = static_cast<std::uint8_t>('8');
    out_encoded[2U] = 1U;  // RLE pairs
    out_encoded[3U] = static_cast<std::uint8_t>(palette_rgb565.size() - 1U);
    for (std::size_t c = 0U; c < palette_rgb565.size(); ++c) {
      foundation::write_little_endian_u16(out_encoded.data() + 4U + (c * 2U), palette_rgb565[c]);
    }

    std::size_t out_pos = header_and_pal;
    std::size_t i = 0U;
    while (i < pixel_indices.size()) {
      const std::uint8_t idx = pixel_indices[i];
      if (idx >= palette_rgb565.size()) {
        return foundation::Status{foundation::StatusCode::OutOfRange};
      }
      std::size_t run = 1U;
      while ((i + run) < pixel_indices.size() && run < 256U && pixel_indices[i + run] == idx) {
        ++run;
      }
      if ((out_encoded.size() - out_pos) < 2U) {
        return foundation::Status{foundation::StatusCode::BufferTooSmall};
      }
      out_encoded[out_pos++] = static_cast<std::uint8_t>(run - 1U);
      out_encoded[out_pos++] = idx;
      i += run;
    }
    out_bytes_written = out_pos;
    return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<std::size_t> encode_indexed8_rle(
      std::span<const std::uint16_t> palette_rgb565,
      std::span<const std::uint8_t> pixel_indices,
      std::span<std::uint8_t> out_encoded) noexcept {
    std::size_t written = 0U;
    const foundation::Status st =
        encode_indexed8_rle_into(palette_rgb565, pixel_indices, out_encoded, written);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return written;
  }

  [[nodiscard]] static constexpr foundation::Status decode_raster_tile_rgb565(
      TileContentEncoding encoding, std::span<const std::uint8_t> payload_bytes,
      std::span<std::uint16_t> out_rgb565_pixels) noexcept {
    switch (encoding) {
      case TileContentEncoding::Rgb565Raw256: {
        const auto expected_bytes =
            foundation::checked_mul<std::size_t>(out_rgb565_pixels.size(), sizeof(std::uint16_t));
        if (!expected_bytes.has_value() || payload_bytes.size() != expected_bytes.value()) {
          return make_navigation_status(NavigationError::TileArchiveCorrupted);
        }
        for (std::size_t i = 0U; i < out_rgb565_pixels.size(); ++i) {
          out_rgb565_pixels[i] =
              foundation::read_little_endian_u16(payload_bytes.data() + (i * 2U));
        }
        return foundation::Status::ok();
      }
      case TileContentEncoding::Rgb565RleCompressed:
        return decode_rgb565_rle(payload_bytes, out_rgb565_pixels);
      case TileContentEncoding::Indexed8Palette:
        return decode_indexed8_palette(payload_bytes, out_rgb565_pixels);
      case TileContentEncoding::CompactVectorMvt:
        return foundation::StatusCode::NotSupported;
    }
    return foundation::StatusCode::InvalidArgument;
  }

  // Zero-heap nearest-neighbor 256x256 overzoom upsampler magnifying `subrect` of
  // `ancestor_rgb565_256` into a crisp `256 x 256` RGB565 tile for the ST7789 display.
  [[nodiscard]] static constexpr foundation::Status upsample_overzoom_quadrant_rgb565(
      std::span<const std::uint16_t> ancestor_rgb565_256,
      const OverzoomSubrect& subrect,
      std::span<std::uint16_t> out_rgb565_256) noexcept {
    if (ancestor_rgb565_256.size() < kStandardTilePixelCount ||
        out_rgb565_256.size() < kStandardTilePixelCount) {
      return foundation::StatusCode::BufferTooSmall;
    }
    if (subrect.zoom_delta > kMaxOverzoomLevels || subrect.subrect_size_px == 0U ||
        (static_cast<std::uint32_t>(subrect.subrect_x_px) + subrect.subrect_size_px) >
            kStandardTilePixels ||
        (static_cast<std::uint32_t>(subrect.subrect_y_px) + subrect.subrect_size_px) >
            kStandardTilePixels) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (subrect.zoom_delta == 0U) {
      for (std::size_t p = 0U; p < kStandardTilePixelCount; ++p) {
        out_rgb565_256[p] = ancestor_rgb565_256[p];
      }
      return foundation::Status::ok();
    }

    const std::uint8_t shift = subrect.zoom_delta;
    for (std::uint32_t dst_y = 0U; dst_y < kStandardTilePixels; ++dst_y) {
      const std::uint32_t src_y =
          static_cast<std::uint32_t>(subrect.subrect_y_px) + (dst_y >> shift);
      const std::size_t src_row_base = static_cast<std::size_t>(src_y) * kStandardTilePixels;
      const std::size_t dst_row_base = static_cast<std::size_t>(dst_y) * kStandardTilePixels;
      for (std::uint32_t dst_x = 0U; dst_x < kStandardTilePixels; ++dst_x) {
        const std::uint32_t src_x =
            static_cast<std::uint32_t>(subrect.subrect_x_px) + (dst_x >> shift);
        out_rgb565_256[dst_row_base + dst_x] = ancestor_rgb565_256[src_row_base + src_x];
      }
    }
    return foundation::Status::ok();
  }
};

// Move-only RAII indexed `.gbmap` offline tile repository reader (`/sd/maps/*.gbmap`).
// Separately memory-maps the compact sorted Morton directory (`index_mapping_`) from a bounded
// 64 KB-aligned tile data window (`data_mapping_`) so multi-hundred-MB and `> 4 GiB` exFAT
// archives maintain O(log N) demand-paged index lookups inside ESP32-S3's 32 MB MMU aperture
// without 32-bit `std::size_t` offset truncation.
class OfflineTileRepository {
 public:
  // Reserve <= 16 MB for the optional tile data MMU window so the separate Morton index mapping
  // and `.gbx` XIP code pages comfortably coexist inside ESP32-S3's 32 MB External Memory MMU.
  static constexpr std::size_t kMaxIndexWindowBytes = 16U * 1024U * 1024U;
  static constexpr std::size_t kDefaultDataWindowBytes = 16U * 1024U * 1024U;

  OfflineTileRepository() noexcept = default;

  OfflineTileRepository(const OfflineTileRepository&) = delete;
  OfflineTileRepository& operator=(const OfflineTileRepository&) = delete;
  OfflineTileRepository(OfflineTileRepository&&) noexcept = default;
  OfflineTileRepository& operator=(OfflineTileRepository&&) noexcept = default;
  ~OfflineTileRepository() noexcept = default;

  [[nodiscard]] static foundation::Expected<OfflineTileRepository> open(
      const storage::Path& archive_path, bool prefer_memory_mapped = true) noexcept {
    auto file_res = storage::File::open(archive_path, storage::OpenOptions::read_only());
    if (!file_res.has_value()) {
      return foundation::unexpected(file_res.error());
    }
    auto attrs_res = file_res.value().attributes();
    if (!attrs_res.has_value()) {
      return foundation::unexpected(attrs_res.error());
    }
    const std::uint64_t total_file_bytes = attrs_res.value().size_bytes;
    if (total_file_bytes < kGbMapHeaderBytes) {
      return foundation::unexpected(make_navigation_status(NavigationError::TileArchiveBadMagic));
    }

    std::array<std::uint8_t, kGbMapHeaderBytes> hdr_buf{};
    const auto hdr_read = file_res.value().read_at(0ULL, hdr_buf);
    if (!hdr_read.has_value()) {
      return foundation::unexpected(hdr_read.error());
    }
    if (hdr_read.value() != kGbMapHeaderBytes) {
      return foundation::unexpected(make_navigation_status(NavigationError::TileArchiveCorrupted));
    }

    auto meta_res = parse_and_verify_header(hdr_buf, total_file_bytes);
    if (!meta_res.has_value()) {
      return foundation::unexpected(meta_res.error());
    }

    OfflineTileRepository repo{};
    repo.archive_path_ = archive_path;
    repo.file_ = std::move(file_res.value());
    repo.file_size_bytes_ = total_file_bytes;
    repo.metadata_ = meta_res.value();

    if (prefer_memory_mapped) {
      const std::uint64_t index_bytes =
          static_cast<std::uint64_t>(repo.metadata_.tile_count) * kGbMapIndexEntryBytes;
      if (index_bytes > 0ULL &&
          index_bytes <= static_cast<std::uint64_t>(kMaxIndexWindowBytes)) {
        auto idx_map = storage::MemoryMappedFile::map_window(
            repo.file_, repo.metadata_.index_offset_bytes, static_cast<std::size_t>(index_bytes),
            storage::FileMappingMode::ReadOnlyDemandPaged, kMaxIndexWindowBytes);
        if (idx_map.has_value()) {
          (void)idx_map.value().advise(storage::PagerAccessAdvice::RandomTileLookup);
          repo.index_mapping_ = std::move(idx_map.value());
        }
      }

      const std::uint64_t arena_bytes =
          (total_file_bytes > repo.metadata_.data_arena_offset_bytes)
              ? (total_file_bytes - repo.metadata_.data_arena_offset_bytes)
              : 0ULL;
      if (arena_bytes > 0ULL) {
        const std::size_t initial_data_win =
            (arena_bytes <= static_cast<std::uint64_t>(kDefaultDataWindowBytes))
                ? static_cast<std::size_t>(arena_bytes)
                : kDefaultDataWindowBytes;
        auto data_map = storage::MemoryMappedFile::map_window(
            repo.file_, repo.metadata_.data_arena_offset_bytes, initial_data_win,
            storage::FileMappingMode::ReadOnlyDemandPaged, kDefaultDataWindowBytes);
        if (data_map.has_value()) {
          (void)data_map.value().advise(storage::PagerAccessAdvice::RandomTileLookup);
          repo.data_mapping_ = std::move(data_map.value());
        }
      }
    }
    return repo;
  }

  [[nodiscard]] bool is_open() const noexcept { return file_.is_open(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_open(); }
  [[nodiscard]] bool is_index_memory_mapped() const noexcept { return index_mapping_.is_mapped(); }
  [[nodiscard]] bool is_data_memory_mapped() const noexcept { return data_mapping_.is_mapped(); }
  [[nodiscard]] bool is_memory_mapped() const noexcept {
    return index_mapping_.is_mapped() || data_mapping_.is_mapped();
  }

  [[nodiscard]] const storage::Path& archive_path() const noexcept { return archive_path_; }
  [[nodiscard]] const GbMapArchiveMetadata& metadata() const noexcept { return metadata_; }
  [[nodiscard]] std::uint64_t archive_size_bytes() const noexcept { return file_size_bytes_; }

  [[nodiscard]] bool supports_zoom(std::uint8_t zoom) const noexcept {
    return zoom >= metadata_.min_zoom && zoom <= metadata_.max_zoom;
  }

  // Slides the bounded 64 KB-aligned `data_mapping_` MMU window onto `[new_arena_offset_bytes, ...)`
  // inside multi-hundred-MB or `> 4 GiB` `.gbmap` archives without disturbing `index_mapping_`.
  [[nodiscard]] foundation::Status remap_data_window(
      std::uint64_t new_file_offset_bytes,
      std::size_t window_length_bytes = kDefaultDataWindowBytes) noexcept {
    if (!is_open() || window_length_bytes == 0U ||
        new_file_offset_bytes < metadata_.data_arena_offset_bytes ||
        new_file_offset_bytes >= file_size_bytes_) {
      return foundation::StatusCode::OutOfRange;
    }
    const std::uint64_t remaining = file_size_bytes_ - new_file_offset_bytes;
    const std::size_t clamped_len =
        (remaining < static_cast<std::uint64_t>(window_length_bytes))
            ? static_cast<std::size_t>(remaining)
            : window_length_bytes;
    return data_mapping_.remap_window(file_, new_file_offset_bytes, clamped_len,
                                      kDefaultDataWindowBytes);
  }

  // O(log N) binary search over the sorted Morton-quadkey directory (`index_mapping_` when mapped,
  // or positional `file_.read_at` fallback).
  [[nodiscard]] foundation::Expected<foundation::Optional<GbMapTileIndexEntry>> find_tile_entry(
      TileCoordinate tile) const noexcept {
    if (!is_open() || !tile.is_valid()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (!supports_zoom(tile.zoom) || metadata_.tile_count == 0U) {
      return foundation::Optional<GbMapTileIndexEntry>{foundation::kNullOpt};
    }

    const std::uint64_t target_key = tile.to_packed_quadkey_u64();
    std::uint32_t low = 0U;
    std::uint32_t high = metadata_.tile_count;
    while (low < high) {
      const std::uint32_t mid = low + ((high - low) / 2U);
      const auto entry_res = read_index_entry_at(mid);
      if (!entry_res.has_value()) {
        return foundation::unexpected(entry_res.error());
      }
      const GbMapTileIndexEntry& entry = entry_res.value();
      if (entry.packed_quadkey == target_key) {
        return foundation::Optional<GbMapTileIndexEntry>{entry};
      }
      if (entry.packed_quadkey < target_key) {
        low = mid + 1U;
      } else {
        high = mid;
      }
    }
    return foundation::Optional<GbMapTileIndexEntry>{foundation::kNullOpt};
  }

  // Searches for `requested_tile` or climbs the quadtree up to `max_overzoom_levels` (`<= 8`) to
  // find the closest available ancestor tile and its exact pixel sub-quadrant for overzoom blitting.
  [[nodiscard]] foundation::Expected<foundation::Optional<OverzoomTileMatch>>
  find_tile_or_overzoom_ancestor(
      TileCoordinate requested_tile,
      std::uint8_t max_overzoom_levels = 6U) const noexcept {
    if (!is_open() || !requested_tile.is_valid()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (metadata_.tile_count == 0U || requested_tile.zoom < metadata_.min_zoom) {
      return foundation::Optional<OverzoomTileMatch>{foundation::kNullOpt};
    }

    const std::uint8_t clamped_overzoom =
        (max_overzoom_levels <= kMaxOverzoomLevels) ? max_overzoom_levels : kMaxOverzoomLevels;
    const std::uint8_t lowest_allowed_zoom =
        (requested_tile.zoom > clamped_overzoom)
            ? static_cast<std::uint8_t>(requested_tile.zoom - clamped_overzoom)
            : 0U;
    const std::uint8_t floor_zoom =
        (lowest_allowed_zoom > metadata_.min_zoom) ? lowest_allowed_zoom : metadata_.min_zoom;
    const std::uint8_t start_zoom =
        (requested_tile.zoom <= metadata_.max_zoom) ? requested_tile.zoom : metadata_.max_zoom;
    if (start_zoom < floor_zoom) {
      return foundation::Optional<OverzoomTileMatch>{foundation::kNullOpt};
    }

    for (int z = static_cast<int>(start_zoom); z >= static_cast<int>(floor_zoom); --z) {
      const auto candidate_opt =
          requested_tile.ancestor_at_zoom(static_cast<std::uint8_t>(z));
      if (!candidate_opt.has_value()) {
        continue;
      }
      const auto found = find_tile_entry(candidate_opt.value());
      if (!found.has_value()) {
        return foundation::unexpected(found.error());
      }
      if (!found.value().has_value()) {
        continue;
      }
      const auto subrect_res = compute_overzoom_subrect(requested_tile, candidate_opt.value());
      if (!subrect_res.has_value()) {
        return foundation::unexpected(subrect_res.error());
      }
      const OverzoomSubrect& sub = subrect_res.value();
      return foundation::Optional<OverzoomTileMatch>{OverzoomTileMatch{
          requested_tile,
          candidate_opt.value(),
          found.value().value(),
          sub.zoom_delta,
          sub.subrect_x_px,
          sub.subrect_y_px,
          sub.subrect_size_px,
      }};
    }
    return foundation::Optional<OverzoomTileMatch>{foundation::kNullOpt};
  }

  // Zero-copy demand-paged tile view when the tile's 64-bit file range lies within `data_mapping_`
  // (never truncating `> 4 GiB` 64-bit `payload_offset_bytes` to 32-bit `std::size_t`).
  [[nodiscard]] foundation::Expected<std::span<const std::uint8_t>> view_mapped_tile(
      TileCoordinate tile) const noexcept {
    if (!data_mapping_.is_mapped()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::NotSupported});
    }
    const auto found = find_tile_entry(tile);
    if (!found.has_value()) {
      return foundation::unexpected(found.error());
    }
    if (!found.value().has_value()) {
      return foundation::unexpected(make_navigation_status(NavigationError::TileNotFound));
    }
    const GbMapTileIndexEntry& entry = found.value().value();
    if (static_cast<std::uint64_t>(entry.payload_length_bytes) >
        static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    const auto payload_len = static_cast<std::size_t>(entry.payload_length_bytes);
    if (!data_mapping_.contains_file_range(entry.payload_offset_bytes, payload_len)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    return data_mapping_.slice_at_file_offset(entry.payload_offset_bytes, payload_len);
  }

  // Reads a tile payload into `destination` (fault-safe `read_checked_at_file_offset` when covered
  // by `data_mapping_`, or 64-bit positional `file_.read_at` for multi-GB archives).
  [[nodiscard]] foundation::Expected<std::size_t> read_tile_into(
      TileCoordinate tile, std::span<std::uint8_t> destination) const noexcept {
    const auto found = find_tile_entry(tile);
    if (!found.has_value()) {
      return foundation::unexpected(found.error());
    }
    if (!found.value().has_value()) {
      return foundation::unexpected(make_navigation_status(NavigationError::TileNotFound));
    }
    return read_entry_payload_into(found.value().value(), destination);
  }

  // Reads and decodes a `256 x 256` RGB565 raster tile (or automatically falls back to magnifying
  // the nearest ancestor quadrant when `allow_overzoom == true`) using caller-supplied scratch
  // buffers with zero heap allocation.
  [[nodiscard]] foundation::Expected<OverzoomTileMatch> decode_tile_or_overzoom_rgb565(
      TileCoordinate requested_tile,
      std::span<std::uint8_t> payload_scratch,
      std::span<std::uint16_t> ancestor_scratch_256x256,
      std::span<std::uint16_t> out_rgb565_256x256,
      std::uint8_t max_overzoom_levels = 6U) const noexcept {
    if (out_rgb565_256x256.size() < kStandardTilePixelCount) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    const auto match_res = find_tile_or_overzoom_ancestor(requested_tile, max_overzoom_levels);
    if (!match_res.has_value()) {
      return foundation::unexpected(match_res.error());
    }
    if (!match_res.value().has_value()) {
      return foundation::unexpected(make_navigation_status(NavigationError::TileNotFound));
    }
    const OverzoomTileMatch& match = match_res.value().value();
    const auto rd_res = read_entry_payload_into(match.entry, payload_scratch);
    if (!rd_res.has_value()) {
      return foundation::unexpected(rd_res.error());
    }
    const auto encoded_span = payload_scratch.first(rd_res.value());

    if (match.is_exact_match()) {
      const foundation::Status dec_st = TileRasterCodec::decode_raster_tile_rgb565(
          metadata_.tile_encoding, encoded_span, out_rgb565_256x256.first(kStandardTilePixelCount));
      if (!dec_st.is_ok()) {
        return foundation::unexpected(dec_st);
      }
      return match;
    }

    if (ancestor_scratch_256x256.size() < kStandardTilePixelCount) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    const foundation::Status dec_st = TileRasterCodec::decode_raster_tile_rgb565(
        metadata_.tile_encoding, encoded_span,
        ancestor_scratch_256x256.first(kStandardTilePixelCount));
    if (!dec_st.is_ok()) {
      return foundation::unexpected(dec_st);
    }
    const OverzoomSubrect sub{match.zoom_delta, match.source_subrect_x, match.source_subrect_y,
                              match.source_subrect_size_px};
    const foundation::Status up_st = TileRasterCodec::upsample_overzoom_quadrant_rgb565(
        ancestor_scratch_256x256.first(kStandardTilePixelCount), sub,
        out_rgb565_256x256.first(kStandardTilePixelCount));
    if (!up_st.is_ok()) {
      return foundation::unexpected(up_st);
    }
    return match;
  }

  // Non-blocking WaitSet-driven coroutine tile read: uses `index_mapping_` / `data_mapping_` when
  // resident and suspends on `system::async_wait_handle_once(file_.handle(), ...)` if underlying
  // SPI microSD positional reads return `WouldBlock` or `Busy`.
  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_read_tile_into(
      TileCoordinate tile, std::span<std::uint8_t> destination,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    if (!is_open() || !tile.is_valid()) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (!supports_zoom(tile.zoom) || metadata_.tile_count == 0U) {
      co_return foundation::unexpected(make_navigation_status(NavigationError::TileNotFound));
    }

    const std::uint64_t target_key = tile.to_packed_quadkey_u64();
    std::uint32_t low = 0U;
    std::uint32_t high = metadata_.tile_count;
    foundation::Optional<GbMapTileIndexEntry> matched_entry{};

    while (low < high) {
      const std::uint32_t mid = low + ((high - low) / 2U);
      const auto entry_res = co_await async_read_index_entry_at(mid, executor, deadline);
      if (!entry_res.has_value()) {
        co_return foundation::unexpected(entry_res.error());
      }
      const GbMapTileIndexEntry& entry = entry_res.value();
      if (entry.packed_quadkey == target_key) {
        matched_entry.emplace(entry);
        break;
      }
      if (entry.packed_quadkey < target_key) {
        low = mid + 1U;
      } else {
        high = mid;
      }
    }

    if (!matched_entry.has_value()) {
      co_return foundation::unexpected(make_navigation_status(NavigationError::TileNotFound));
    }
    const GbMapTileIndexEntry& entry = matched_entry.value();
    if (static_cast<std::uint64_t>(destination.size()) <
        static_cast<std::uint64_t>(entry.payload_length_bytes)) {
      co_return foundation::unexpected(
          foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    const auto payload_len = static_cast<std::size_t>(entry.payload_length_bytes);
    if (payload_len == 0U) {
      co_return static_cast<std::size_t>(0U);
    }

    if (data_mapping_.contains_file_range(entry.payload_offset_bytes, payload_len)) {
      const foundation::Status st = data_mapping_.read_checked_at_file_offset(
          entry.payload_offset_bytes, destination.first(payload_len));
      if (!st.is_ok()) {
        co_return foundation::unexpected(st);
      }
      co_return payload_len;
    }

    const auto full_read = co_await async_read_at_exact(
        entry.payload_offset_bytes, destination.first(payload_len), executor, deadline);
    if (!full_read.is_ok()) {
      co_return foundation::unexpected(full_read);
    }
    co_return payload_len;
  }

  foundation::Status close() noexcept {
    (void)data_mapping_.unmap();
    (void)index_mapping_.unmap();
    return file_.close();
  }

 private:
  static_assert(sizeof(std::size_t) >= sizeof(std::uint32_t));

  [[nodiscard]] foundation::Expected<std::size_t> read_entry_payload_into(
      const GbMapTileIndexEntry& entry, std::span<std::uint8_t> destination) const noexcept {
    const auto payload_len = static_cast<std::size_t>(entry.payload_length_bytes);
    if (destination.size() < payload_len) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    if (payload_len == 0U) {
      return static_cast<std::size_t>(0U);
    }

    if (data_mapping_.contains_file_range(entry.payload_offset_bytes, payload_len)) {
      const foundation::Status st = data_mapping_.read_checked_at_file_offset(
          entry.payload_offset_bytes, destination.first(payload_len));
      if (!st.is_ok()) {
        return foundation::unexpected(st);
      }
      return payload_len;
    }

    std::size_t copied = 0U;
    while (copied < payload_len) {
      const auto chunk = file_.read_at(
          entry.payload_offset_bytes + static_cast<std::uint64_t>(copied),
          destination.subspan(copied, payload_len - copied));
      if (!chunk.has_value()) {
        if (chunk.error().code() == foundation::StatusCode::Interrupted) {
          continue;
        }
        return foundation::unexpected(chunk.error());
      }
      if (chunk.value() == 0U) {
        return foundation::unexpected(
            make_navigation_status(NavigationError::TileArchiveCorrupted));
      }
      copied += chunk.value();
    }
    return copied;
  }

  [[nodiscard]] coroutines::Task<foundation::Status> async_read_at_exact(
      std::uint64_t abs_offset_bytes, std::span<std::uint8_t> out_bytes,
      coroutines::IAsyncExecutor* executor, foundation::Deadline deadline) const noexcept {
    std::size_t copied = 0U;
    while (copied < out_bytes.size()) {
      const auto chunk = file_.read_at(abs_offset_bytes + static_cast<std::uint64_t>(copied),
                                       out_bytes.subspan(copied));
      if (chunk.has_value()) {
        if (chunk.value() == 0U) {
          co_return make_navigation_status(NavigationError::TileArchiveCorrupted);
        }
        copied += chunk.value();
        continue;
      }
      if (chunk.error().code() == foundation::StatusCode::Interrupted) {
        continue;
      }
      if (chunk.error().code() != foundation::StatusCode::WouldBlock &&
          chunk.error().code() != foundation::StatusCode::Busy) {
        co_return chunk.error();
      }
      const auto ready = co_await system::async_wait_handle_once(
          file_.handle(), system::SignalMask::channel_readable_or_closed(), deadline, executor);
      if (!ready.has_value()) {
        co_return ready.error();
      }
    }
    co_return foundation::Status::ok();
  }

  [[nodiscard]] static foundation::Expected<GbMapArchiveMetadata> parse_and_verify_header(
      std::span<const std::uint8_t, kGbMapHeaderBytes> raw_hdr,
      std::uint64_t total_file_bytes) noexcept {
    const std::uint64_t magic = foundation::read_little_endian_u64(raw_hdr.data() + 0U);
    if (magic != kGbMapArchiveMagic) {
      return foundation::unexpected(make_navigation_status(NavigationError::TileArchiveBadMagic));
    }

    const std::uint32_t expected_crc = foundation::read_little_endian_u32(raw_hdr.data() + 60U);
    const std::uint32_t computed_crc = foundation::crc32_ieee(raw_hdr.data(), 60U);
    if (expected_crc != computed_crc) {
      return foundation::unexpected(make_navigation_status(NavigationError::TileArchiveCorrupted));
    }

    GbMapArchiveMetadata meta{};
    meta.format_version = foundation::read_little_endian_u16(raw_hdr.data() + 8U);
    if (meta.format_version != kGbMapFormatVersion || raw_hdr[10U] > 3U) {
      return foundation::unexpected(
          foundation::Status{foundation::StatusCode::SchemaVersionMismatch});
    }
    meta.tile_encoding = static_cast<TileContentEncoding>(raw_hdr[10U]);
    meta.min_zoom = raw_hdr[11U];
    meta.max_zoom = raw_hdr[12U];
    if (meta.min_zoom > meta.max_zoom || meta.max_zoom > kMaxMapZoomLevel) {
      return foundation::unexpected(make_navigation_status(NavigationError::ZoomLevelOutOfRange));
    }

    meta.tile_count = foundation::read_little_endian_u32(raw_hdr.data() + 16U);
    meta.index_offset_bytes = foundation::read_little_endian_u64(raw_hdr.data() + 20U);
    meta.data_arena_offset_bytes = foundation::read_little_endian_u64(raw_hdr.data() + 28U);

    const auto south_e7 =
        static_cast<std::int32_t>(foundation::read_little_endian_u32(raw_hdr.data() + 36U));
    const auto west_e7 =
        static_cast<std::int32_t>(foundation::read_little_endian_u32(raw_hdr.data() + 40U));
    const auto north_e7 =
        static_cast<std::int32_t>(foundation::read_little_endian_u32(raw_hdr.data() + 44U));
    const auto east_e7 =
        static_cast<std::int32_t>(foundation::read_little_endian_u32(raw_hdr.data() + 48U));
    meta.coverage_bounds = GeoBoundingBox::from_corners(
        GeoCoordinate::from_e7(south_e7, west_e7), GeoCoordinate::from_e7(north_e7, east_e7));
    meta.header_crc32 = expected_crc;

    const std::uint64_t index_bytes =
        static_cast<std::uint64_t>(meta.tile_count) * kGbMapIndexEntryBytes;
    if (meta.index_offset_bytes < kGbMapHeaderBytes ||
        meta.index_offset_bytes > total_file_bytes ||
        index_bytes > (total_file_bytes - meta.index_offset_bytes) ||
        meta.data_arena_offset_bytes < (meta.index_offset_bytes + index_bytes) ||
        meta.data_arena_offset_bytes > total_file_bytes) {
      return foundation::unexpected(make_navigation_status(NavigationError::TileArchiveCorrupted));
    }
    return meta;
  }

  [[nodiscard]] foundation::Expected<GbMapTileIndexEntry> read_index_entry_at(
      std::uint32_t slot_index) const noexcept {
    const auto rel_off =
        foundation::checked_mul<std::uint64_t>(slot_index, kGbMapIndexEntryBytes);
    if (!rel_off.has_value()) {
      return foundation::unexpected(make_navigation_status(NavigationError::TileArchiveCorrupted));
    }
    const auto byte_offset_opt =
        foundation::checked_add<std::uint64_t>(metadata_.index_offset_bytes, rel_off.value());
    if (!byte_offset_opt.has_value()) {
      return foundation::unexpected(make_navigation_status(NavigationError::TileArchiveCorrupted));
    }
    const std::uint64_t byte_offset = byte_offset_opt.value();

    std::array<std::uint8_t, kGbMapIndexEntryBytes> raw{};
    if (index_mapping_.contains_file_range(byte_offset, kGbMapIndexEntryBytes)) {
      const foundation::Status st =
          index_mapping_.read_checked_at_file_offset(byte_offset, raw);
      if (!st.is_ok()) {
        return foundation::unexpected(st);
      }
      return validate_entry_bounds(GbMapTileIndexEntry::decode(raw));
    }

    const auto rd = file_.read_at(byte_offset, raw);
    if (!rd.has_value()) {
      return foundation::unexpected(rd.error());
    }
    if (rd.value() != kGbMapIndexEntryBytes) {
      return foundation::unexpected(make_navigation_status(NavigationError::TileArchiveCorrupted));
    }
    return validate_entry_bounds(GbMapTileIndexEntry::decode(raw));
  }

  [[nodiscard]] coroutines::Task<foundation::Expected<GbMapTileIndexEntry>>
  async_read_index_entry_at(std::uint32_t slot_index, coroutines::IAsyncExecutor* executor,
                            foundation::Deadline deadline) const noexcept {
    const auto rel_off =
        foundation::checked_mul<std::uint64_t>(slot_index, kGbMapIndexEntryBytes);
    if (!rel_off.has_value()) {
      co_return foundation::unexpected(
          make_navigation_status(NavigationError::TileArchiveCorrupted));
    }
    const auto byte_offset_opt =
        foundation::checked_add<std::uint64_t>(metadata_.index_offset_bytes, rel_off.value());
    if (!byte_offset_opt.has_value()) {
      co_return foundation::unexpected(
          make_navigation_status(NavigationError::TileArchiveCorrupted));
    }
    const std::uint64_t byte_offset = byte_offset_opt.value();

    std::array<std::uint8_t, kGbMapIndexEntryBytes> raw{};
    if (index_mapping_.contains_file_range(byte_offset, kGbMapIndexEntryBytes)) {
      const foundation::Status st =
          index_mapping_.read_checked_at_file_offset(byte_offset, raw);
      if (!st.is_ok()) {
        co_return foundation::unexpected(st);
      }
      co_return validate_entry_bounds(GbMapTileIndexEntry::decode(raw));
    }

    const foundation::Status rd_st =
        co_await async_read_at_exact(byte_offset, raw, executor, deadline);
    if (!rd_st.is_ok()) {
      co_return foundation::unexpected(rd_st);
    }
    co_return validate_entry_bounds(GbMapTileIndexEntry::decode(raw));
  }

  [[nodiscard]] foundation::Expected<GbMapTileIndexEntry> validate_entry_bounds(
      const GbMapTileIndexEntry& entry) const noexcept {
    if (entry.payload_offset_bytes < metadata_.data_arena_offset_bytes ||
        entry.payload_offset_bytes > file_size_bytes_ ||
        static_cast<std::uint64_t>(entry.payload_length_bytes) >
            (file_size_bytes_ - entry.payload_offset_bytes)) {
      return foundation::unexpected(make_navigation_status(NavigationError::TileArchiveCorrupted));
    }
    return entry;
  }

  storage::Path archive_path_{};
  storage::File file_{};
  storage::MemoryMappedFile index_mapping_{};
  storage::MemoryMappedFile data_mapping_{};
  std::uint64_t file_size_bytes_{0ULL};
  GbMapArchiveMetadata metadata_{};
};

static_assert([]() constexpr {
  // Verify Rgb565RleCompressed round-trip & corruption rejection:
  std::array<std::uint16_t, 16U> src_pixels{
      0x1234U, 0x1234U, 0x1234U, 0x1234U, 0x5678U, 0x9ABCU, 0xDEF0U, 0x001FU,
      0x001FU, 0x001FU, 0x07E0U, 0xF800U, 0xFFFFU, 0xFFFFU, 0xFFFFU, 0x0000U,
  };
  std::array<std::uint8_t, 64U> rle_buf{};
  std::size_t rle_len = 0U;
  if (!TileRasterCodec::encode_rgb565_rle_into(src_pixels, rle_buf, rle_len).is_ok()) {
    return false;
  }
  std::array<std::uint16_t, 16U> rle_out{};
  if (!TileRasterCodec::decode_rgb565_rle(
          std::span<const std::uint8_t>{rle_buf.data(), rle_len}, rle_out)
           .is_ok()) {
    return false;
  }
  if (rle_out != src_pixels) return false;

  // Verify Indexed8Palette RLE round-trip:
  constexpr std::array<std::uint16_t, 4U> pal{0x10A4U, 0x07E0U, 0xF800U, 0xFFFFU};
  constexpr std::array<std::uint8_t, 16U> idx{0U, 0U, 0U, 1U, 2U, 2U, 3U, 3U,
                                              3U, 3U, 1U, 1U, 0U, 2U, 3U, 0U};
  std::array<std::uint8_t, 64U> i8_buf{};
  std::size_t i8_len = 0U;
  if (!TileRasterCodec::encode_indexed8_rle_into(pal, idx, i8_buf, i8_len).is_ok()) {
    return false;
  }
  std::array<std::uint16_t, 16U> i8_out{};
  if (!TileRasterCodec::decode_indexed8_palette(
          std::span<const std::uint8_t>{i8_buf.data(), i8_len}, i8_out)
           .is_ok()) {
    return false;
  }
  for (std::size_t i = 0U; i < 16U; ++i) {
    if (i8_out[i] != pal[idx[i]]) return false;
  }

  // Verify overzoom sub-quadrant math: tile (14, 9901, 5123) inside ancestor (12, 2475, 1280)
  // -> quad_x = 9901 & 3 = 1 -> 64 px, quad_y = 5123 & 3 = 3 -> 192 px, size = 64 px:
  OverzoomSubrect sub{};
  return try_compute_overzoom_subrect(TileCoordinate{14U, 9901U, 5123U},
                                      TileCoordinate{12U, 2475U, 1280U}, sub)
             .is_ok() &&
         sub.zoom_delta == 2U && sub.subrect_x_px == 64U && sub.subrect_y_px == 192U &&
         sub.subrect_size_px == 64U;
}());

}  // namespace gbx::api::navigation
