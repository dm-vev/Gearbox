/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   TelegramMediaPreview.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for telegram media preview.
 * Primary types: TranscodedPreviewFormat, TelegramMediaPreview.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Foundation/StaticString.hpp"

namespace gbx::api::companion {

// Pixel packing used by `gearbox-bridge` when transcoding large Telegram photos / document
// previews down to T-Deck Plus's 320x240 IPS TFT viewport.
enum class TranscodedPreviewFormat : std::uint8_t {
  None = 0,
  Rgb565LittleEndian = 1,      // 16 bits/pixel direct ST7789 framebuffer blit
  DitheredGrayscale4Bit = 2,   // 4 bits/pixel Floyd-Steinberg / Atkinson grayscale (4x smaller!)
  DitheredPalette4Bit = 3,     // 4 bits/pixel indexed 16-color RGB565 palette header + packed nibbles
};

// Bridge-transcoded 320x240-fitted thumbnail & downloadable full attachment descriptor.
struct TelegramMediaPreview {
  static constexpr std::uint16_t kMaxViewportWidth = 320U;
  static constexpr std::uint16_t kMaxViewportHeight = 240U;
  static constexpr std::size_t kMaxMimeTypeBytes = 47U;
  static constexpr std::size_t kMaxFileNameBytes = 95U;

  std::uint64_t file_id{0ULL};
  foundation::StaticString<kMaxMimeTypeBytes> mime_type{};
  foundation::StaticString<kMaxFileNameBytes> file_name{};
  std::uint64_t original_bytes{0ULL};
  std::uint32_t preview_payload_bytes{0U};
  std::uint16_t preview_width{0U};
  std::uint16_t preview_height{0U};
  TranscodedPreviewFormat preview_format{TranscodedPreviewFormat::None};
  bool preview_cached_on_sd{false};
  bool original_saved_on_sd{false};
  storage::Path local_preview_sd_path{};
  storage::Path downloaded_attachment_sd_path{};

  [[nodiscard]] constexpr bool has_visual_preview() const noexcept {
    return preview_format != TranscodedPreviewFormat::None && preview_width > 0U &&
           preview_height > 0U;
  }

  [[nodiscard]] constexpr bool fits_tdeck_screen() const noexcept {
    return preview_width <= kMaxViewportWidth && preview_height <= kMaxViewportHeight;
  }

  [[nodiscard]] constexpr std::size_t expected_uncompressed_preview_bytes() const noexcept {
    const std::size_t pixels =
        static_cast<std::size_t>(preview_width) * static_cast<std::size_t>(preview_height);
    switch (preview_format) {
      case TranscodedPreviewFormat::None:
        return 0U;
      case TranscodedPreviewFormat::Rgb565LittleEndian:
        return pixels * 2U;
      case TranscodedPreviewFormat::DitheredGrayscale4Bit:
        return (pixels + 1U) / 2U;
      case TranscodedPreviewFormat::DitheredPalette4Bit:
        return (16U * 2U) + ((pixels + 1U) / 2U);
    }
    return 0U;
  }

  [[nodiscard]] bool is_image_attachment() const noexcept {
    return mime_type.starts_with("image/");
  }
};

static_assert(TelegramMediaPreview{
                  0ULL, {}, {}, 0ULL, 0U, 160U, 120U,
                  TranscodedPreviewFormat::Rgb565LittleEndian, false, false, {}, {}}
                  .expected_uncompressed_preview_bytes() == 38'400U);

}  // namespace gbx::api::companion
