/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   Painter.hpp
 *
 * High-level clipped 2D drawing context for primitives, bitmaps, and text.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Graphics/Bitmap.hpp"
#include "gbx/Api/Graphics/BitmapFont.hpp"
#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/DirtyRegionBatch.hpp"
#include "gbx/Api/Graphics/Palette.hpp"
#include "gbx/Api/Graphics/PixelBuffer.hpp"
#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/Graphics/TextMetrics.hpp"
#include "gbx/Api/Graphics/TextShaper.hpp"
#include "gbx/Foundation/Optional.hpp"

namespace gbx::api::graphics {

// Stateful clipped 2D RGB565 software renderer operating over a `PixelBuffer` and automatically
// recording damaged rectangles into an optional `DirtyRegionBatch` for minimal SPI DMA commits.
class Painter {
 public:
  static constexpr std::size_t kMaxClipDepth = 16U;

  class ScopedClip {
   public:
    constexpr ScopedClip(Painter& target_painter, const Rectangle& local_clip) noexcept
        : painter_(&target_painter), pushed_(target_painter.push_clip(local_clip)) {}

    ScopedClip(const ScopedClip&) = delete;
    ScopedClip& operator=(const ScopedClip&) = delete;

    constexpr ~ScopedClip() noexcept {
      if (pushed_ && painter_ != nullptr) {
        painter_->pop_clip();
      }
    }

    [[nodiscard]] constexpr bool is_visible() const noexcept {
      return painter_ != nullptr && !painter_->current_clip().is_empty();
    }

   private:
    Painter* painter_{nullptr};
    bool pushed_{false};
  };

  constexpr Painter() noexcept = default;

  constexpr explicit Painter(PixelBuffer target_buffer,
                             DirtyRegionBatch* dirty_tracker = nullptr) noexcept
      : target_(target_buffer), dirty_(dirty_tracker) {
    clip_stack_[0] = target_.bounds();
    clip_depth_ = 1U;
  }

  [[nodiscard]] constexpr bool is_valid() const noexcept { return !target_.empty(); }
  [[nodiscard]] constexpr PixelBuffer& target() noexcept { return target_; }
  [[nodiscard]] constexpr const PixelBuffer& target() const noexcept { return target_; }
  [[nodiscard]] constexpr DirtyRegionBatch* dirty_batch() noexcept { return dirty_; }

  [[nodiscard]] constexpr Rectangle current_clip() const noexcept {
    return (clip_depth_ > 0U) ? clip_stack_[clip_depth_ - 1U] : Rectangle{};
  }

  [[nodiscard]] constexpr Point translation() const noexcept { return translation_; }
  constexpr void set_translation(Point offset) noexcept { translation_ = offset; }

  // Pushes a new clip rectangle (in translated local coordinates), intersecting with the active clip.
  [[nodiscard]] constexpr bool push_clip(const Rectangle& local_clip) noexcept {
    if (clip_depth_ >= kMaxClipDepth) {
      return false;
    }
    const Rectangle device_clip = to_device_rect(local_clip);
    clip_stack_[clip_depth_] = current_clip().intersection(device_clip);
    ++clip_depth_;
    return true;
  }

  constexpr void pop_clip() noexcept {
    if (clip_depth_ > 1U) {
      --clip_depth_;
    }
  }

  constexpr void reset_clip() noexcept {
    clip_stack_[0] = target_.bounds();
    clip_depth_ = 1U;
  }

  constexpr void clear(ColorRgb565 fill_color) noexcept {
    fill_device_rect(current_clip(), fill_color);
  }

  constexpr void draw_pixel(Point local_pt, ColorRgb565 color) noexcept {
    const Point dev = to_device_point(local_pt);
    if (!current_clip().contains(dev)) {
      return;
    }
    target_.set_pixel(dev.x, dev.y, color);
    record_dirty(Rectangle{dev.x, dev.y, 1U, 1U});
  }

  constexpr void draw_hline(Point local_start, std::uint16_t length, ColorRgb565 color) noexcept {
    if (length == 0U) {
      return;
    }
    fill_rect(Rectangle{local_start.x, local_start.y, length, 1U}, color);
  }

  constexpr void draw_vline(Point local_start, std::uint16_t length, ColorRgb565 color) noexcept {
    if (length == 0U) {
      return;
    }
    fill_rect(Rectangle{local_start.x, local_start.y, 1U, length}, color);
  }

  constexpr void fill_rect(const Rectangle& local_rect, ColorRgb565 color) noexcept {
    fill_device_rect(to_device_rect(local_rect), color);
  }

  constexpr void stroke_rect(const Rectangle& local_rect, ColorRgb565 border_color,
                             std::uint8_t thickness = 1U) noexcept {
    if (local_rect.is_empty() || thickness == 0U) {
      return;
    }
    if (static_cast<std::uint32_t>(thickness) * 2U >= local_rect.width ||
        static_cast<std::uint32_t>(thickness) * 2U >= local_rect.height) {
      fill_rect(local_rect, border_color);
      return;
    }
    const std::uint16_t t = thickness;
    fill_rect(Rectangle{local_rect.x, local_rect.y, local_rect.width, t}, border_color);
    fill_rect(
        Rectangle{local_rect.x,
                  Point::saturate_i16(local_rect.bottom() - static_cast<std::int32_t>(t)),
                  local_rect.width, t},
        border_color);
    const std::uint16_t side_h = static_cast<std::uint16_t>(local_rect.height - (2U * t));
    const std::int16_t side_y = Point::saturate_i16(local_rect.top() + static_cast<std::int32_t>(t));
    fill_rect(Rectangle{local_rect.x, side_y, t, side_h}, border_color);
    fill_rect(Rectangle{Point::saturate_i16(local_rect.right() - static_cast<std::int32_t>(t)),
                        side_y, t, side_h},
              border_color);
  }

  // Fills a vertical gradient row-by-row using precomputed integer linear interpolation
  // (DESIGN_SYSTEM.md §3 & §5 blue focus cursor ramp).
  constexpr void fill_vertical_gradient(const Rectangle& local_rect, ColorRgb565 top_color,
                                        ColorRgb565 bottom_color) noexcept {
    const Rectangle dev_rect = to_device_rect(local_rect);
    const Rectangle clipped = dev_rect.intersection(current_clip());
    if (clipped.is_empty() || dev_rect.height == 0U) {
      return;
    }
    const std::uint32_t denom = (dev_rect.height > 1U) ? (dev_rect.height - 1U) : 1U;
    for (std::uint16_t row = 0U; row < clipped.height; ++row) {
      const std::int32_t abs_y = clipped.top() + static_cast<std::int32_t>(row);
      const auto rel_y = static_cast<std::uint32_t>(abs_y - dev_rect.top());
      const auto factor = static_cast<std::uint8_t>((rel_y * 255U) / denom);
      const ColorRgb565 row_color = ColorRgb565::lerp(top_color, bottom_color, factor);
      std::span<ColorRgb565> dst_row = target_.row_span(static_cast<std::uint16_t>(abs_y));
      const auto start_x = static_cast<std::size_t>(clipped.x);
      for (std::uint16_t col = 0U; col < clipped.width; ++col) {
        dst_row[start_x + col] = row_color;
      }
    }
    record_dirty(clipped);
  }

  // Renders the canonical DESIGN_SYSTEM.md §5 communicator focus cursor:
  // 1px dark outer contour, blue vertical gradient fill, and 1px inner top highlight glint
  // (glint suppressed while `is_pressed` is true).
  constexpr void draw_focus_cursor(const Rectangle& local_rect, ColorRgb565 outer_border,
                                   ColorRgb565 gradient_top, ColorRgb565 gradient_bottom,
                                   ColorRgb565 inner_glint, bool is_pressed = false) noexcept {
    if (local_rect.is_empty()) {
      return;
    }
    stroke_rect(local_rect, outer_border, 1U);
    const Rectangle inner = local_rect.inset(1);
    if (inner.is_empty()) {
      return;
    }
    fill_vertical_gradient(inner, gradient_top, gradient_bottom);
    if (!is_pressed && inner.height >= 2U) {
      draw_hline(inner.origin(), inner.width, inner_glint);
    }
  }

  // Integer-only rounded rectangle fill (supports pill badges & toast banners up to radius 12 px).
  constexpr void fill_rounded_rect(const Rectangle& local_rect, std::uint8_t radius_px,
                                   ColorRgb565 color) noexcept {
    if (local_rect.is_empty()) {
      return;
    }
    const std::uint16_t max_r_w = static_cast<std::uint16_t>(local_rect.width / 2U);
    const std::uint16_t max_r_h = static_cast<std::uint16_t>(local_rect.height / 2U);
    std::uint8_t r = radius_px;
    if (r > max_r_w) {
      r = static_cast<std::uint8_t>(max_r_w);
    }
    if (r > max_r_h) {
      r = static_cast<std::uint8_t>(max_r_h);
    }
    if (r == 0U) {
      fill_rect(local_rect, color);
      return;
    }

    for (std::uint16_t ry = 0U; ry < local_rect.height; ++ry) {
      std::uint16_t inset_px = 0U;
      if (ry < r) {
        inset_px = corner_inset_for_row(r, static_cast<std::uint8_t>(r - 1U - ry));
      } else if (ry >= static_cast<std::uint16_t>(local_rect.height - r)) {
        const auto dist =
            static_cast<std::uint8_t>(ry - static_cast<std::uint16_t>(local_rect.height - r));
        inset_px = corner_inset_for_row(r, dist);
      }
      if (local_rect.width > static_cast<std::uint32_t>(inset_px) * 2U) {
        const std::int16_t row_x =
            Point::saturate_i16(local_rect.left() + static_cast<std::int32_t>(inset_px));
        const std::int16_t row_y =
            Point::saturate_i16(local_rect.top() + static_cast<std::int32_t>(ry));
        const std::uint16_t row_w =
            static_cast<std::uint16_t>(local_rect.width - (2U * inset_px));
        fill_rect(Rectangle{row_x, row_y, row_w, 1U}, color);
      }
    }
  }

  // Instant high-contrast XOR pixel inversion for terminal cursors and monochrome focus flashes.
  constexpr void invert_rect(const Rectangle& local_rect) noexcept {
    const Rectangle clipped = to_device_rect(local_rect).intersection(current_clip());
    if (clipped.is_empty()) {
      return;
    }
    for (std::uint16_t ry = 0U; ry < clipped.height; ++ry) {
      std::span<ColorRgb565> dst_row =
          target_.row_span(static_cast<std::uint16_t>(clipped.top() + ry));
      const auto sx = static_cast<std::size_t>(clipped.x);
      for (std::uint16_t rx = 0U; rx < clipped.width; ++rx) {
        dst_row[sx + rx] = dst_row[sx + rx].inverted();
      }
    }
    record_dirty(clipped);
  }

  // Darkens an existing screen region in-place (used for DESIGN_SYSTEM.md §6 modal backdrop dimming).
  constexpr void dim_rect(const Rectangle& local_rect, std::uint8_t darken_amount = 140U) noexcept {
    const Rectangle clipped = to_device_rect(local_rect).intersection(current_clip());
    if (clipped.is_empty() || darken_amount == 0U) {
      return;
    }
    for (std::uint16_t ry = 0U; ry < clipped.height; ++ry) {
      std::span<ColorRgb565> dst_row =
          target_.row_span(static_cast<std::uint16_t>(clipped.top() + ry));
      const auto sx = static_cast<std::size_t>(clipped.x);
      for (std::uint16_t rx = 0U; rx < clipped.width; ++rx) {
        dst_row[sx + rx] = dst_row[sx + rx].darken(darken_amount);
      }
    }
    record_dirty(clipped);
  }

  // Composites a `BitmapView` (raw RGB565, color-keyed, 1-bit mask, indexed 4/8-bit, or RLE).
  constexpr foundation::Status draw_bitmap(Point local_origin, const BitmapView& bitmap,
                                           PaletteView palette = PaletteView{}) noexcept {
    if (bitmap.empty()) {
      return foundation::Status::ok();
    }
    const Point dev_origin = to_device_point(local_origin);
    const Rectangle dst_full = Rectangle::from_origin_size(dev_origin, bitmap.extent());
    const Rectangle clipped = dst_full.intersection(current_clip());
    if (clipped.is_empty()) {
      return foundation::Status::ok();
    }

    BitmapScanlineDecoder decoder{bitmap, palette};
    const auto skip_top = static_cast<std::uint16_t>(clipped.top() - dst_full.top());
    const auto src_x_off = static_cast<std::size_t>(clipped.left() - dst_full.left());

    for (std::uint16_t s = 0U; s < skip_top; ++s) {
      const foundation::Status st = decoder.skip_next_scanline();
      if (!st.is_ok()) {
        return st;
      }
    }

    for (std::uint16_t ry = 0U; ry < clipped.height; ++ry) {
      std::span<ColorRgb565> full_row =
          target_.row_span(static_cast<std::uint16_t>(clipped.top() + ry));
      std::span<ColorRgb565> dst_slice =
          full_row.subspan(static_cast<std::size_t>(clipped.x), clipped.width);
      const foundation::Status st = decoder.composite_next_scanline(dst_slice, src_x_off);
      if (!st.is_ok()) {
        return st;
      }
    }
    record_dirty(clipped);
    return foundation::Status::ok();
  }

  // Draws a packed MSB-first 1-bit icon mask (e.g. 28x26 communicator tile or 12x12 status icon).
  constexpr void draw_icon_1bit(
      Point local_origin, std::span<const std::uint8_t> mask_bytes, Size icon_extent,
      ColorRgb565 foreground,
      foundation::Optional<ColorRgb565> background = foundation::kNullOpt) noexcept {
    if (icon_extent.is_empty()) {
      return;
    }
    if (background.has_value()) {
      fill_rect(Rectangle::from_origin_size(local_origin, icon_extent), background.value());
    }
    const Point dev_origin = to_device_point(local_origin);
    const Rectangle dst_full = Rectangle::from_origin_size(dev_origin, icon_extent);
    const Rectangle clipped = dst_full.intersection(current_clip());
    if (clipped.is_empty()) {
      return;
    }

    const std::size_t row_bytes = (static_cast<std::size_t>(icon_extent.width) + 7U) / 8U;
    for (std::uint16_t ry = 0U; ry < clipped.height; ++ry) {
      const auto src_y = static_cast<std::size_t>((clipped.top() - dst_full.top()) + ry);
      if ((src_y + 1U) * row_bytes > mask_bytes.size()) {
        break;
      }
      const std::span<const std::uint8_t> mask_row =
          mask_bytes.subspan(src_y * row_bytes, row_bytes);
      std::span<ColorRgb565> dst_row =
          target_.row_span(static_cast<std::uint16_t>(clipped.top() + ry));
      for (std::uint16_t rx = 0U; rx < clipped.width; ++rx) {
        const auto src_x = static_cast<std::size_t>((clipped.left() - dst_full.left()) + rx);
        if (extract_packed_index(IndexedPixelDepth::Bits1, mask_row, src_x) != 0U) {
          dst_row[static_cast<std::size_t>(clipped.x) + rx] = foreground;
        }
      }
    }
    record_dirty(clipped);
  }

  // Renders single-line UTF-8 text from top-left `local_top_left` using integer pixel coordinates.
  // Supports `pixel_scale = 2` for DESIGN_SYSTEM.md §4 large-print ebook reading mode.
  constexpr std::uint16_t draw_text(Point local_top_left, const BitmapFont& font,
                                    std::string_view utf8_text, ColorRgb565 text_color,
                                    std::uint8_t pixel_scale = 1U) noexcept {
    if (utf8_text.empty() || current_clip().is_empty()) {
      return 0U;
    }
    const std::uint8_t scale = (pixel_scale == 0U) ? 1U : pixel_scale;
    const Point dev_top_left = to_device_point(local_top_left);

    std::int32_t pen_x = dev_top_left.x;
    std::size_t cursor = 0U;
    char32_t prev_cp = 0U;
    Rectangle dirty_acc{};

    while (cursor < utf8_text.size()) {
      if (utf8_text[cursor] == '\n' || utf8_text[cursor] == '\r') {
        break;
      }
      const DisplayGrapheme g = TextShaper::decode_grapheme(utf8_text.substr(cursor));
      cursor += (g.byte_length == 0U) ? 1U : g.byte_length;
      if (g.is_soft_hyphen) {
        continue;
      }
      if (prev_cp != 0U) {
        pen_x += static_cast<std::int32_t>(font.kerning_between(prev_cp, g.display_codepoint)) *
                 static_cast<std::int32_t>(scale);
      }

      const ResolvedGlyph glyph = font.lookup_glyph(g.display_codepoint);
      const std::int32_t gx_origin =
          pen_x + (static_cast<std::int32_t>(glyph.descriptor.offset_x) * scale);
      const std::int32_t gy_origin =
          static_cast<std::int32_t>(dev_top_left.y) +
          (static_cast<std::int32_t>(glyph.descriptor.offset_y) * scale);
      const auto scaled_w = static_cast<std::uint16_t>(glyph.descriptor.width_px * scale);
      const auto scaled_h = static_cast<std::uint16_t>(glyph.descriptor.height_px * scale);

      const Rectangle glyph_box =
          Rectangle::from_origin_size(Point{Point::saturate_i16(gx_origin),
                                            Point::saturate_i16(gy_origin)},
                                      Size{scaled_w, scaled_h});
      const Rectangle clipped_glyph = glyph_box.intersection(current_clip());
      if (!clipped_glyph.is_empty() && !glyph.mask_bytes.empty()) {
        for (std::uint16_t dy = 0U; dy < clipped_glyph.height; ++dy) {
          const auto screen_y = static_cast<std::int32_t>(clipped_glyph.y) + dy;
          const auto src_gy = static_cast<std::uint8_t>((screen_y - gy_origin) / scale);
          std::span<ColorRgb565> dst_row = target_.row_span(static_cast<std::uint16_t>(screen_y));
          for (std::uint16_t dx = 0U; dx < clipped_glyph.width; ++dx) {
            const auto screen_x = static_cast<std::int32_t>(clipped_glyph.x) + dx;
            const auto src_gx = static_cast<std::uint8_t>((screen_x - gx_origin) / scale);
            if (glyph.sample_pixel(src_gx, src_gy)) {
              dst_row[static_cast<std::size_t>(screen_x)] = text_color;
            }
          }
        }
        dirty_acc = dirty_acc.bounding_union(clipped_glyph);
      }

      pen_x += static_cast<std::int32_t>(glyph.descriptor.advance_px) * scale;
      prev_cp = g.display_codepoint;
    }

    if (!dirty_acc.is_empty()) {
      record_dirty(dirty_acc);
    }
    const std::int32_t total_w = pen_x - static_cast<std::int32_t>(dev_top_left.x);
    return (total_w <= 0) ? 0U
                          : ((total_w > 0xFFFF) ? static_cast<std::uint16_t>(0xFFFFU)
                                                : static_cast<std::uint16_t>(total_w));
  }

  // Draws single-line aligned & ellipsized UTF-8 text bounded cleanly inside `local_box`.
  constexpr std::uint16_t draw_text_ellipsized(
      const Rectangle& local_box, const BitmapFont& font, std::string_view utf8_text,
      ColorRgb565 text_color, TextEllipsisMode ellipsis = TextEllipsisMode::End,
      TextAlignment h_align = TextAlignment::Left,
      VerticalTextAlignment v_align = VerticalTextAlignment::Middle) noexcept {
    if (local_box.is_empty() || utf8_text.empty()) {
      return 0U;
    }
    std::array<char, 256U> ellipsized_scratch{};
    const std::string_view fitted = TextShaper::ellipsize(
        font, utf8_text, local_box.width, ellipsis,
        std::span<char>{ellipsized_scratch.data(), ellipsized_scratch.size()});
    const TextMeasurement m = TextShaper::measure_single_line(font, fitted, local_box.width);

    std::int32_t draw_x = local_box.left();
    if (h_align == TextAlignment::Center && local_box.width > m.width_px) {
      draw_x += static_cast<std::int32_t>((local_box.width - m.width_px) / 2U);
    } else if (h_align == TextAlignment::Right && local_box.width > m.width_px) {
      draw_x += static_cast<std::int32_t>(local_box.width - m.width_px);
    }

    std::int32_t draw_y = local_box.top();
    const std::uint16_t lh = font.line_height();
    if (v_align == VerticalTextAlignment::Middle && local_box.height > lh) {
      draw_y += static_cast<std::int32_t>((local_box.height - lh) / 2U);
    } else if (v_align == VerticalTextAlignment::Bottom && local_box.height > lh) {
      draw_y += static_cast<std::int32_t>(local_box.height - lh);
    }

    ScopedClip guard{*this, local_box};
    if (!guard.is_visible()) {
      return 0U;
    }
    return draw_text(Point{Point::saturate_i16(draw_x), Point::saturate_i16(draw_y)}, font, fitted,
                     text_color);
  }

  constexpr void blit_buffer(Point local_dst, const ConstPixelBuffer& src,
                             const Rectangle& src_rect) noexcept {
    const Point dev_dst = to_device_point(local_dst);
    PixelBuffer clipped_target = target_.sub_view(current_clip());
    if (clipped_target.empty()) {
      return;
    }
    const Point rel_dst = dev_dst.translated(-current_clip().left(), -current_clip().top());
    const Rectangle painted = clipped_target.blit(rel_dst, src, src_rect);
    if (!painted.is_empty()) {
      record_dirty(painted.translated(current_clip().left(), current_clip().top()));
    }
  }

 private:
  [[nodiscard]] constexpr Point to_device_point(Point local_pt) const noexcept {
    return local_pt + translation_;
  }

  [[nodiscard]] constexpr Rectangle to_device_rect(const Rectangle& local_rect) const noexcept {
    return local_rect.translated(translation_.x, translation_.y);
  }

  constexpr void fill_device_rect(const Rectangle& device_rect, ColorRgb565 color) noexcept {
    const Rectangle clipped = device_rect.intersection(current_clip());
    if (clipped.is_empty()) {
      return;
    }
    const Rectangle painted = target_.fill_rect(clipped, color);
    if (!painted.is_empty()) {
      record_dirty(painted);
    }
  }

  constexpr void record_dirty(const Rectangle& device_rect) noexcept {
    if (dirty_ != nullptr && !device_rect.is_empty()) {
      dirty_->mark_dirty(device_rect);
    }
  }

  // Integer circle chord inset `r - floor(sqrt(r^2 - dy^2))` without `<cmath>` or floats.
  [[nodiscard]] static constexpr std::uint16_t corner_inset_for_row(
      std::uint8_t radius, std::uint8_t dy_from_center) noexcept {
    const std::uint32_t r2 = static_cast<std::uint32_t>(radius) * radius;
    const std::uint32_t y2 = static_cast<std::uint32_t>(dy_from_center) * dy_from_center;
    if (y2 >= r2) {
      return radius;
    }
    const std::uint32_t target_sq = r2 - y2;
    std::uint32_t dx = radius;
    while (dx > 0U && (dx * dx) > target_sq) {
      --dx;
    }
    return static_cast<std::uint16_t>((radius > dx) ? (radius - dx) : 0U);
  }

  PixelBuffer target_{};
  DirtyRegionBatch* dirty_{nullptr};
  Point translation_{0, 0};
  std::array<Rectangle, kMaxClipDepth> clip_stack_{};
  std::size_t clip_depth_{0U};
};

}  // namespace gbx::api::graphics
