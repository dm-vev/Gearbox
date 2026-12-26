/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   Bitmap.hpp
 *
 * Immutable packed bitmap view supporting 1-bpp, indexed, and RGB565 blits.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/Palette.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::graphics {

enum class BitmapFormat : std::uint8_t {
  RawRgb565 = 0U,          // Uncompressed little-endian 16-bit RGB565 scanlines
  Rgb565ColorKey = 1U,     // Uncompressed RGB565 with transparent `color_key_rgb565`
  AlphaMask1Bit = 2U,      // Packed 1-bit MSB-first silhouette/icon mask (e.g. 28x26 tiles)
  Indexed4Bit = 3U,        // Packed 4-bit palette-indexed sprite
  Indexed8Bit = 4U,        // 8-bit palette-indexed dithered bridge thumbnail
  RleRgb565 = 5U,          // PackBits-style per-row RLE-compressed RGB565 sprite/wallpaper
  RleAlphaMask1Bit = 6U,   // Byte-wise RLE-compressed 1-bit alpha mask
};

// Fixed 16-byte wire header (`"GXBM"`) for XIP Flash / SD bitmap resources and bridge thumbnails.
struct BitmapHeader {
  static constexpr std::uint32_t kMagic = 0x4D425847U;  // 'G','X','B','M' little-endian
  static constexpr std::uint8_t kFormatVersion = 1U;

  std::uint32_t magic{kMagic};
  std::uint8_t version{kFormatVersion};
  BitmapFormat format{BitmapFormat::RawRgb565};
  std::uint16_t color_key_rgb565{0U};
  std::uint16_t width{0U};
  std::uint16_t height{0U};
  std::uint32_t payload_bytes{0U};

  [[nodiscard]] constexpr foundation::Status validate(
      std::size_t available_payload_bytes) const noexcept {
    if (magic != kMagic) {
      return foundation::StatusCode::MalformedPayload;
    }
    if (version != kFormatVersion) {
      return foundation::StatusCode::SchemaVersionMismatch;
    }
    if (width == 0U || height == 0U || width > 2048U || height > 2048U) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (available_payload_bytes < payload_bytes) {
      return foundation::StatusCode::BufferTooSmall;
    }
    switch (format) {
      case BitmapFormat::RawRgb565:
      case BitmapFormat::Rgb565ColorKey: {
        const std::size_t needed =
            static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 2U;
        return (payload_bytes >= needed) ? foundation::Status::ok()
                                         : foundation::Status{foundation::StatusCode::MalformedPayload};
      }
      case BitmapFormat::AlphaMask1Bit: {
        const std::size_t row_bytes = (static_cast<std::size_t>(width) + 7U) / 8U;
        return (payload_bytes >= row_bytes * height)
                   ? foundation::Status::ok()
                   : foundation::Status{foundation::StatusCode::MalformedPayload};
      }
      case BitmapFormat::Indexed4Bit: {
        const std::size_t row_bytes = (static_cast<std::size_t>(width) + 1U) / 2U;
        return (payload_bytes >= row_bytes * height)
                   ? foundation::Status::ok()
                   : foundation::Status{foundation::StatusCode::MalformedPayload};
      }
      case BitmapFormat::Indexed8Bit: {
        return (payload_bytes >= static_cast<std::size_t>(width) * height)
                   ? foundation::Status::ok()
                   : foundation::Status{foundation::StatusCode::MalformedPayload};
      }
      case BitmapFormat::RleRgb565:
      case BitmapFormat::RleAlphaMask1Bit:
        return (payload_bytes > 0U) ? foundation::Status::ok()
                                    : foundation::Status{foundation::StatusCode::MalformedPayload};
    }
    return foundation::StatusCode::NotSupported;
  }
};

static_assert(sizeof(BitmapHeader) == 16U);

// Non-owning immutable bitmap descriptor over Flash XIP or PSRAM sprite data.
class BitmapView {
 public:
  constexpr BitmapView() noexcept = default;

  constexpr BitmapView(BitmapFormat fmt, Size bitmap_extent,
                       std::span<const std::uint8_t> raw_payload,
                       ColorRgb565 color_key = colors::kBlack,
                       ColorRgb565 mask_foreground = colors::kWhite) noexcept
      : format_(fmt),
        extent_(bitmap_extent),
        payload_(raw_payload),
        color_key_(color_key),
        mask_foreground_(mask_foreground) {}

  [[nodiscard]] static foundation::Expected<BitmapView> parse_wire_bytes(
      std::span<const std::uint8_t> wire_blob,
      ColorRgb565 mask_foreground = colors::kWhite) noexcept {
    if (wire_blob.size() < sizeof(BitmapHeader)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    const auto rd_u16 = [&](std::size_t off) noexcept -> std::uint16_t {
      return static_cast<std::uint16_t>(static_cast<std::uint16_t>(wire_blob[off]) |
                                        (static_cast<std::uint16_t>(wire_blob[off + 1U]) << 8U));
    };
    const auto rd_u32 = [&](std::size_t off) noexcept -> std::uint32_t {
      return static_cast<std::uint32_t>(wire_blob[off]) |
             (static_cast<std::uint32_t>(wire_blob[off + 1U]) << 8U) |
             (static_cast<std::uint32_t>(wire_blob[off + 2U]) << 16U) |
             (static_cast<std::uint32_t>(wire_blob[off + 3U]) << 24U);
    };

    BitmapHeader hdr{};
    hdr.magic = rd_u32(0U);
    hdr.version = wire_blob[4U];
    hdr.format = static_cast<BitmapFormat>(wire_blob[5U]);
    hdr.color_key_rgb565 = rd_u16(6U);
    hdr.width = rd_u16(8U);
    hdr.height = rd_u16(10U);
    hdr.payload_bytes = rd_u32(12U);

    const std::span<const std::uint8_t> body = wire_blob.subspan(sizeof(BitmapHeader));
    const foundation::Status st = hdr.validate(body.size());
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return BitmapView{
        hdr.format,
        Size{hdr.width, hdr.height},
        body.subspan(0U, hdr.payload_bytes),
        ColorRgb565::from_raw(hdr.color_key_rgb565),
        mask_foreground,
    };
  }

  [[nodiscard]] constexpr bool empty() const noexcept {
    return extent_.is_empty() || payload_.empty();
  }
  [[nodiscard]] constexpr BitmapFormat format() const noexcept { return format_; }
  [[nodiscard]] constexpr Size extent() const noexcept { return extent_; }
  [[nodiscard]] constexpr std::uint16_t width() const noexcept { return extent_.width; }
  [[nodiscard]] constexpr std::uint16_t height() const noexcept { return extent_.height; }
  [[nodiscard]] constexpr ColorRgb565 color_key() const noexcept { return color_key_; }
  [[nodiscard]] constexpr ColorRgb565 mask_foreground() const noexcept { return mask_foreground_; }
  [[nodiscard]] constexpr std::span<const std::uint8_t> payload() const noexcept {
    return payload_;
  }

 private:
  BitmapFormat format_{BitmapFormat::RawRgb565};
  Size extent_{};
  std::span<const std::uint8_t> payload_{};
  ColorRgb565 color_key_{colors::kBlack};
  ColorRgb565 mask_foreground_{colors::kWhite};
};

// Zero-heap streaming scanline decoder supporting raw, palette-indexed, 1-bit mask, and RLE bitmaps.
// RLE packet encoding:
//   control `0x00..0x7F` -> literal run of `(control + 1)` elements
//   control `0x80..0xFF` -> repeat run of `(control - 127)` copies of the following element
class BitmapScanlineDecoder {
 public:
  constexpr explicit BitmapScanlineDecoder(BitmapView bitmap,
                                           PaletteView palette = PaletteView{}) noexcept
      : bitmap_(bitmap), palette_(palette) {}

  constexpr void rewind() noexcept {
    current_row_ = 0U;
    stream_cursor_ = 0U;
  }

  [[nodiscard]] constexpr std::uint16_t current_row() const noexcept { return current_row_; }
  [[nodiscard]] constexpr bool is_finished() const noexcept {
    return bitmap_.empty() || current_row_ >= bitmap_.height();
  }

  // Composites the next scanline onto `destination_row` (which already holds the background pixels
  // for transparent color-key / 1-bit alpha-mask formats) and advances `current_row()`.
  [[nodiscard]] constexpr foundation::Status composite_next_scanline(
      std::span<ColorRgb565> destination_row,
      std::size_t src_x_offset = 0U) noexcept {
    if (bitmap_.empty()) {
      return foundation::StatusCode::InvalidState;
    }
    if (current_row_ >= bitmap_.height()) {
      return foundation::StatusCode::OutOfRange;
    }
    const std::uint16_t bmp_w = bitmap_.width();
    if (src_x_offset >= bmp_w) {
      return skip_next_scanline();
    }
    const std::size_t copy_count =
        (destination_row.size() <= (bmp_w - src_x_offset)) ? destination_row.size()
                                                           : (bmp_w - src_x_offset);

    const std::span<const std::uint8_t> data = bitmap_.payload();
    switch (bitmap_.format()) {
      case BitmapFormat::RawRgb565:
      case BitmapFormat::Rgb565ColorKey: {
        const std::size_t row_bytes = static_cast<std::size_t>(bmp_w) * 2U;
        if (stream_cursor_ + row_bytes > data.size()) {
          return foundation::StatusCode::MalformedPayload;
        }
        const bool keyed = (bitmap_.format() == BitmapFormat::Rgb565ColorKey);
        for (std::size_t x = 0U; x < copy_count; ++x) {
          const std::size_t off = stream_cursor_ + (src_x_offset + x) * 2U;
          const auto word = static_cast<std::uint16_t>(
              static_cast<std::uint16_t>(data[off]) |
              (static_cast<std::uint16_t>(data[off + 1U]) << 8U));
          const ColorRgb565 px = ColorRgb565::from_raw(word);
          if (!keyed || px != bitmap_.color_key()) {
            destination_row[x] = px;
          }
        }
        stream_cursor_ += row_bytes;
        ++current_row_;
        return foundation::Status::ok();
      }

      case BitmapFormat::AlphaMask1Bit: {
        const std::size_t row_bytes = (static_cast<std::size_t>(bmp_w) + 7U) / 8U;
        if (stream_cursor_ + row_bytes > data.size()) {
          return foundation::StatusCode::MalformedPayload;
        }
        const std::span<const std::uint8_t> row_slice = data.subspan(stream_cursor_, row_bytes);
        for (std::size_t x = 0U; x < copy_count; ++x) {
          if (extract_packed_index(IndexedPixelDepth::Bits1, row_slice, src_x_offset + x) != 0U) {
            destination_row[x] = bitmap_.mask_foreground();
          }
        }
        stream_cursor_ += row_bytes;
        ++current_row_;
        return foundation::Status::ok();
      }

      case BitmapFormat::Indexed4Bit: {
        const std::size_t row_bytes = (static_cast<std::size_t>(bmp_w) + 1U) / 2U;
        if (stream_cursor_ + row_bytes > data.size()) {
          return foundation::StatusCode::MalformedPayload;
        }
        const foundation::Status st = expand_indexed_scanline(
            IndexedPixelDepth::Bits4, data.subspan(stream_cursor_, row_bytes), src_x_offset,
            destination_row.subspan(0U, copy_count), palette_);
        if (!st.is_ok()) {
          return st;
        }
        stream_cursor_ += row_bytes;
        ++current_row_;
        return foundation::Status::ok();
      }

      case BitmapFormat::Indexed8Bit: {
        const std::size_t row_bytes = bmp_w;
        if (stream_cursor_ + row_bytes > data.size()) {
          return foundation::StatusCode::MalformedPayload;
        }
        const foundation::Status st = expand_indexed_scanline(
            IndexedPixelDepth::Bits8, data.subspan(stream_cursor_, row_bytes), src_x_offset,
            destination_row.subspan(0U, copy_count), palette_);
        if (!st.is_ok()) {
          return st;
        }
        stream_cursor_ += row_bytes;
        ++current_row_;
        return foundation::Status::ok();
      }

      case BitmapFormat::RleRgb565: {
        std::size_t produced = 0U;
        while (produced < bmp_w) {
          if (stream_cursor_ >= data.size()) {
            return foundation::StatusCode::MalformedPayload;
          }
          const std::uint8_t ctrl = data[stream_cursor_++];
          if (ctrl < 0x80U) {
            const std::size_t run_len = static_cast<std::size_t>(ctrl) + 1U;
            if (produced + run_len > bmp_w || stream_cursor_ + (run_len * 2U) > data.size()) {
              return foundation::StatusCode::MalformedPayload;
            }
            for (std::size_t i = 0U; i < run_len; ++i) {
              const auto word = static_cast<std::uint16_t>(
                  static_cast<std::uint16_t>(data[stream_cursor_]) |
                  (static_cast<std::uint16_t>(data[stream_cursor_ + 1U]) << 8U));
              stream_cursor_ += 2U;
              if (produced >= src_x_offset && (produced - src_x_offset) < copy_count) {
                destination_row[produced - src_x_offset] = ColorRgb565::from_raw(word);
              }
              ++produced;
            }
          } else {
            const std::size_t run_len = static_cast<std::size_t>(ctrl - 127U);
            if (produced + run_len > bmp_w || stream_cursor_ + 2U > data.size()) {
              return foundation::StatusCode::MalformedPayload;
            }
            const auto word = static_cast<std::uint16_t>(
                static_cast<std::uint16_t>(data[stream_cursor_]) |
                (static_cast<std::uint16_t>(data[stream_cursor_ + 1U]) << 8U));
            stream_cursor_ += 2U;
            const ColorRgb565 repeated = ColorRgb565::from_raw(word);
            for (std::size_t i = 0U; i < run_len; ++i) {
              if (produced >= src_x_offset && (produced - src_x_offset) < copy_count) {
                destination_row[produced - src_x_offset] = repeated;
              }
              ++produced;
            }
          }
        }
        ++current_row_;
        return foundation::Status::ok();
      }

      case BitmapFormat::RleAlphaMask1Bit: {
        const std::size_t row_bytes = (static_cast<std::size_t>(bmp_w) + 7U) / 8U;
        std::size_t decoded_bytes = 0U;
        while (decoded_bytes < row_bytes) {
          if (stream_cursor_ >= data.size()) {
            return foundation::StatusCode::MalformedPayload;
          }
          const std::uint8_t ctrl = data[stream_cursor_++];
          const bool literal = (ctrl < 0x80U);
          const std::size_t run_len =
              literal ? (static_cast<std::size_t>(ctrl) + 1U) : static_cast<std::size_t>(ctrl - 127U);
          if (decoded_bytes + run_len > row_bytes) {
            return foundation::StatusCode::MalformedPayload;
          }
          if (literal && stream_cursor_ + run_len > data.size()) {
            return foundation::StatusCode::MalformedPayload;
          }
          if (!literal && stream_cursor_ >= data.size()) {
            return foundation::StatusCode::MalformedPayload;
          }
          const std::uint8_t repeated_byte = literal ? 0U : data[stream_cursor_++];
          for (std::size_t i = 0U; i < run_len; ++i) {
            const std::uint8_t mask_byte = literal ? data[stream_cursor_++] : repeated_byte;
            for (std::uint8_t bit = 0U; bit < 8U; ++bit) {
              const std::size_t px_x = (decoded_bytes * 8U) + bit;
              if (px_x >= bmp_w) {
                break;
              }
              if (((mask_byte >> (7U - bit)) & 0x01U) != 0U && px_x >= src_x_offset &&
                  (px_x - src_x_offset) < copy_count) {
                destination_row[px_x - src_x_offset] = bitmap_.mask_foreground();
              }
            }
            ++decoded_bytes;
          }
        }
        ++current_row_;
        return foundation::Status::ok();
      }
    }
    return foundation::StatusCode::NotSupported;
  }

  [[nodiscard]] constexpr foundation::Status skip_next_scanline() noexcept {
    ColorRgb565 dummy_buffer[1]{};
    return composite_next_scanline(std::span<ColorRgb565>{dummy_buffer, 0U}, bitmap_.width());
  }

 private:
  BitmapView bitmap_{};
  PaletteView palette_{};
  std::uint16_t current_row_{0U};
  std::size_t stream_cursor_{0U};
};

}  // namespace gbx::api::graphics
