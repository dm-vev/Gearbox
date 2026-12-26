/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiGraphics
 * File:   PixelBuffer.hpp
 *
 * Non-owning strided RGB565 pixel buffer view with bounds-checked access.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <utility>

#include "gbx/Api/Graphics/ColorRgb565.hpp"
#include "gbx/Api/Graphics/Point.hpp"
#include "gbx/Api/Graphics/Rectangle.hpp"
#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/System/MemoryMappedRegion.hpp"
#include "gbx/Api/System/SharedMemory.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::graphics {

// Read-only 2D view over a strided RGB565 pixel surface.
class ConstPixelBuffer {
 public:
  constexpr ConstPixelBuffer() noexcept = default;

  constexpr ConstPixelBuffer(const ColorRgb565* pixel_data, std::uint16_t buf_width,
                             std::uint16_t buf_height, std::uint16_t row_stride_pixels = 0U) noexcept
      : data_(pixel_data),
        width_((pixel_data != nullptr) ? buf_width : 0U),
        height_((pixel_data != nullptr) ? buf_height : 0U),
        stride_pixels_((pixel_data == nullptr)
                           ? 0U
                           : ((row_stride_pixels >= buf_width) ? row_stride_pixels : buf_width)) {}

  [[nodiscard]] static constexpr foundation::Expected<ConstPixelBuffer> from_span(
      std::span<const ColorRgb565> pixels, std::uint16_t buf_width, std::uint16_t buf_height,
      std::uint16_t row_stride_pixels = 0U) noexcept {
    const std::uint16_t effective_stride =
        (row_stride_pixels == 0U) ? buf_width : row_stride_pixels;
    if (buf_width == 0U || buf_height == 0U || effective_stride < buf_width) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::size_t needed =
        static_cast<std::size_t>(buf_height - 1U) * static_cast<std::size_t>(effective_stride) +
        static_cast<std::size_t>(buf_width);
    if (pixels.size() < needed) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    return ConstPixelBuffer{pixels.data(), buf_width, buf_height, effective_stride};
  }

  [[nodiscard]] constexpr bool empty() const noexcept {
    return data_ == nullptr || width_ == 0U || height_ == 0U;
  }

  [[nodiscard]] constexpr std::uint16_t width() const noexcept { return width_; }
  [[nodiscard]] constexpr std::uint16_t height() const noexcept { return height_; }
  [[nodiscard]] constexpr Size extent() const noexcept { return Size{width_, height_}; }
  [[nodiscard]] constexpr std::uint16_t stride_pixels() const noexcept { return stride_pixels_; }
  [[nodiscard]] constexpr Rectangle bounds() const noexcept {
    return Rectangle{0, 0, width_, height_};
  }
  [[nodiscard]] constexpr bool is_contiguous() const noexcept { return stride_pixels_ == width_; }
  [[nodiscard]] constexpr const ColorRgb565* data() const noexcept { return data_; }

  [[nodiscard]] constexpr std::span<const ColorRgb565> row_span(std::uint16_t row_y) const noexcept {
    if (empty() || row_y >= height_) {
      return {};
    }
    const std::size_t row_offset =
        static_cast<std::size_t>(row_y) * static_cast<std::size_t>(stride_pixels_);
    return std::span<const ColorRgb565>{data_ + row_offset, width_};
  }

  [[nodiscard]] constexpr foundation::Optional<ColorRgb565> pixel_at(
      std::int16_t px, std::int16_t py) const noexcept {
    if (empty() || px < 0 || py < 0 || static_cast<std::uint16_t>(px) >= width_ ||
        static_cast<std::uint16_t>(py) >= height_) {
      return foundation::kNullOpt;
    }
    const std::size_t idx =
        static_cast<std::size_t>(py) * static_cast<std::size_t>(stride_pixels_) +
        static_cast<std::size_t>(px);
    return data_[idx];
  }

  [[nodiscard]] constexpr ConstPixelBuffer sub_view(const Rectangle& sub_rect) const noexcept {
    const Rectangle clipped = sub_rect.intersection(bounds());
    if (clipped.is_empty() || empty()) {
      return ConstPixelBuffer{};
    }
    const std::size_t start_offset =
        static_cast<std::size_t>(clipped.y) * static_cast<std::size_t>(stride_pixels_) +
        static_cast<std::size_t>(clipped.x);
    return ConstPixelBuffer{data_ + start_offset, clipped.width, clipped.height, stride_pixels_};
  }

 private:
  const ColorRgb565* data_{nullptr};
  std::uint16_t width_{0U};
  std::uint16_t height_{0U};
  std::uint16_t stride_pixels_{0U};
};

// Mutable non-owning 2D RGB565 pixel buffer view (zero heap, supports strided sub-windows).
class PixelBuffer {
 public:
  constexpr PixelBuffer() noexcept = default;

  constexpr PixelBuffer(ColorRgb565* pixel_data, std::uint16_t buf_width, std::uint16_t buf_height,
                        std::uint16_t row_stride_pixels = 0U) noexcept
      : data_(pixel_data),
        width_((pixel_data != nullptr) ? buf_width : 0U),
        height_((pixel_data != nullptr) ? buf_height : 0U),
        stride_pixels_((pixel_data == nullptr)
                           ? 0U
                           : ((row_stride_pixels >= buf_width) ? row_stride_pixels : buf_width)) {}

  [[nodiscard]] static constexpr foundation::Expected<PixelBuffer> from_span(
      std::span<ColorRgb565> pixels, std::uint16_t buf_width, std::uint16_t buf_height,
      std::uint16_t row_stride_pixels = 0U) noexcept {
    const std::uint16_t effective_stride =
        (row_stride_pixels == 0U) ? buf_width : row_stride_pixels;
    if (buf_width == 0U || buf_height == 0U || effective_stride < buf_width) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::size_t needed =
        static_cast<std::size_t>(buf_height - 1U) * static_cast<std::size_t>(effective_stride) +
        static_cast<std::size_t>(buf_width);
    if (pixels.size() < needed) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    return PixelBuffer{pixels.data(), buf_width, buf_height, effective_stride};
  }

  [[nodiscard]] constexpr bool empty() const noexcept {
    return data_ == nullptr || width_ == 0U || height_ == 0U;
  }

  [[nodiscard]] constexpr std::uint16_t width() const noexcept { return width_; }
  [[nodiscard]] constexpr std::uint16_t height() const noexcept { return height_; }
  [[nodiscard]] constexpr Size extent() const noexcept { return Size{width_, height_}; }
  [[nodiscard]] constexpr std::uint16_t stride_pixels() const noexcept { return stride_pixels_; }
  [[nodiscard]] constexpr Rectangle bounds() const noexcept {
    return Rectangle{0, 0, width_, height_};
  }
  [[nodiscard]] constexpr bool is_contiguous() const noexcept { return stride_pixels_ == width_; }

  [[nodiscard]] constexpr ColorRgb565* data() noexcept { return data_; }
  [[nodiscard]] constexpr const ColorRgb565* data() const noexcept { return data_; }

  [[nodiscard]] constexpr ConstPixelBuffer as_const() const noexcept {
    return ConstPixelBuffer{data_, width_, height_, stride_pixels_};
  }
  [[nodiscard]] constexpr operator ConstPixelBuffer() const noexcept { return as_const(); }

  [[nodiscard]] constexpr std::span<ColorRgb565> row_span(std::uint16_t row_y) noexcept {
    if (empty() || row_y >= height_) {
      return {};
    }
    const std::size_t row_offset =
        static_cast<std::size_t>(row_y) * static_cast<std::size_t>(stride_pixels_);
    return std::span<ColorRgb565>{data_ + row_offset, width_};
  }

  [[nodiscard]] constexpr std::span<const ColorRgb565> row_span(
      std::uint16_t row_y) const noexcept {
    return as_const().row_span(row_y);
  }

  [[nodiscard]] constexpr foundation::Optional<ColorRgb565> pixel_at(
      std::int16_t px, std::int16_t py) const noexcept {
    return as_const().pixel_at(px, py);
  }

  constexpr void set_pixel(std::int16_t px, std::int16_t py, ColorRgb565 color) noexcept {
    if (empty() || px < 0 || py < 0 || static_cast<std::uint16_t>(px) >= width_ ||
        static_cast<std::uint16_t>(py) >= height_) {
      return;
    }
    const std::size_t idx =
        static_cast<std::size_t>(py) * static_cast<std::size_t>(stride_pixels_) +
        static_cast<std::size_t>(px);
    data_[idx] = color;
  }

  [[nodiscard]] constexpr PixelBuffer sub_view(const Rectangle& sub_rect) noexcept {
    const Rectangle clipped = sub_rect.intersection(bounds());
    if (clipped.is_empty() || empty()) {
      return PixelBuffer{};
    }
    const std::size_t start_offset =
        static_cast<std::size_t>(clipped.y) * static_cast<std::size_t>(stride_pixels_) +
        static_cast<std::size_t>(clipped.x);
    return PixelBuffer{data_ + start_offset, clipped.width, clipped.height, stride_pixels_};
  }

  constexpr void fill(ColorRgb565 color) noexcept { (void)fill_rect(bounds(), color); }

  // Fills `target_rect` clipped to `bounds()`; returns the clipped rectangle actually modified.
  constexpr Rectangle fill_rect(const Rectangle& target_rect, ColorRgb565 color) noexcept {
    const Rectangle clipped = target_rect.intersection(bounds());
    if (clipped.is_empty() || empty()) {
      return Rectangle{};
    }
    for (std::uint16_t row = 0U; row < clipped.height; ++row) {
      std::span<ColorRgb565> dst_row =
          row_span(static_cast<std::uint16_t>(clipped.y + static_cast<std::int16_t>(row)));
      const auto start_x = static_cast<std::size_t>(clipped.x);
      for (std::uint16_t col = 0U; col < clipped.width; ++col) {
        dst_row[start_x + col] = color;
      }
    }
    return clipped;
  }

  // Copies `src_rect` from `source` to `dst_origin`, clipping against both source and destination
  // bounds and safely handling overlapping intra-buffer scrolls.
  constexpr Rectangle blit(Point dst_origin, const ConstPixelBuffer& source,
                           const Rectangle& src_rect) noexcept {
    if (empty() || source.empty()) {
      return Rectangle{};
    }
    const Rectangle src_clipped = src_rect.intersection(source.bounds());
    if (src_clipped.is_empty()) {
      return Rectangle{};
    }
    const std::int32_t shift_x =
        static_cast<std::int32_t>(src_clipped.x) - static_cast<std::int32_t>(src_rect.x);
    const std::int32_t shift_y =
        static_cast<std::int32_t>(src_clipped.y) - static_cast<std::int32_t>(src_rect.y);
    const Point adjusted_dst = dst_origin.translated(shift_x, shift_y);

    const Rectangle dst_candidate =
        Rectangle::from_origin_size(adjusted_dst, src_clipped.extent());
    const Rectangle dst_clipped = dst_candidate.intersection(bounds());
    if (dst_clipped.is_empty()) {
      return Rectangle{};
    }

    const std::int32_t clip_dx = dst_clipped.left() - static_cast<std::int32_t>(adjusted_dst.x);
    const std::int32_t clip_dy = dst_clipped.top() - static_cast<std::int32_t>(adjusted_dst.y);
    const auto final_src_x = static_cast<std::size_t>(src_clipped.left() + clip_dx);
    const auto final_src_y = static_cast<std::uint16_t>(src_clipped.top() + clip_dy);
    const auto final_dst_x = static_cast<std::size_t>(dst_clipped.x);
    const auto final_dst_y = static_cast<std::uint16_t>(dst_clipped.y);

    const bool reverse_rows = (data_ == source.data() && final_dst_y > final_src_y);
    const bool reverse_cols =
        (data_ == source.data() && final_dst_y == final_src_y && final_dst_x > final_src_x);

    for (std::uint16_t step_y = 0U; step_y < dst_clipped.height; ++step_y) {
      const std::uint16_t ry =
          reverse_rows ? static_cast<std::uint16_t>(dst_clipped.height - 1U - step_y) : step_y;
      const std::span<const ColorRgb565> src_row =
          source.row_span(static_cast<std::uint16_t>(final_src_y + ry));
      std::span<ColorRgb565> dst_row = row_span(static_cast<std::uint16_t>(final_dst_y + ry));
      if (reverse_cols) {
        for (std::uint16_t step_x = 0U; step_x < dst_clipped.width; ++step_x) {
          const std::size_t rx = static_cast<std::size_t>(dst_clipped.width - 1U - step_x);
          dst_row[final_dst_x + rx] = src_row[final_src_x + rx];
        }
      } else {
        for (std::uint16_t rx = 0U; rx < dst_clipped.width; ++rx) {
          dst_row[final_dst_x + rx] = src_row[final_src_x + rx];
        }
      }
    }
    return dst_clipped;
  }

  constexpr Rectangle blit(Point dst_origin, const ConstPixelBuffer& source) noexcept {
    return blit(dst_origin, source, source.bounds());
  }

  // Color-keyed transparent sprite blit skipping pixels equal to `transparent_key`.
  constexpr Rectangle blit_color_key(Point dst_origin, const ConstPixelBuffer& source,
                                     const Rectangle& src_rect,
                                     ColorRgb565 transparent_key) noexcept {
    if (empty() || source.empty()) {
      return Rectangle{};
    }
    const Rectangle src_clipped = src_rect.intersection(source.bounds());
    if (src_clipped.is_empty()) {
      return Rectangle{};
    }
    const Point adjusted_dst = dst_origin.translated(
        static_cast<std::int32_t>(src_clipped.x) - static_cast<std::int32_t>(src_rect.x),
        static_cast<std::int32_t>(src_clipped.y) - static_cast<std::int32_t>(src_rect.y));
    const Rectangle dst_clipped =
        Rectangle::from_origin_size(adjusted_dst, src_clipped.extent()).intersection(bounds());
    if (dst_clipped.is_empty()) {
      return Rectangle{};
    }
    const auto final_src_x = static_cast<std::size_t>(
        src_clipped.left() + (dst_clipped.left() - static_cast<std::int32_t>(adjusted_dst.x)));
    const auto final_src_y = static_cast<std::uint16_t>(
        src_clipped.top() + (dst_clipped.top() - static_cast<std::int32_t>(adjusted_dst.y)));
    const auto final_dst_x = static_cast<std::size_t>(dst_clipped.x);
    const auto final_dst_y = static_cast<std::uint16_t>(dst_clipped.y);

    for (std::uint16_t ry = 0U; ry < dst_clipped.height; ++ry) {
      const std::span<const ColorRgb565> src_row =
          source.row_span(static_cast<std::uint16_t>(final_src_y + ry));
      std::span<ColorRgb565> dst_row = row_span(static_cast<std::uint16_t>(final_dst_y + ry));
      for (std::uint16_t rx = 0U; rx < dst_clipped.width; ++rx) {
        const ColorRgb565 sample = src_row[final_src_x + rx];
        if (sample != transparent_key) {
          dst_row[final_dst_x + rx] = sample;
        }
      }
    }
    return dst_clipped;
  }

 private:
  ColorRgb565* data_{nullptr};
  std::uint16_t width_{0U};
  std::uint16_t height_{0U};
  std::uint16_t stride_pixels_{0U};
};

// Move-only RAII `system::SharedMemory`-backed 2D RGB565 pixel buffer mapped into user space.
class SharedPixelBuffer {
 public:
  SharedPixelBuffer() noexcept = default;
  SharedPixelBuffer(const SharedPixelBuffer&) = delete;
  SharedPixelBuffer& operator=(const SharedPixelBuffer&) = delete;
  SharedPixelBuffer(SharedPixelBuffer&&) noexcept = default;
  SharedPixelBuffer& operator=(SharedPixelBuffer&&) noexcept = default;
  ~SharedPixelBuffer() noexcept = default;

  [[nodiscard]] static foundation::Expected<SharedPixelBuffer> allocate(
      Size buffer_extent = kTDeckDisplaySize,
      system::MemoryPlacement placement = system::MemoryPlacement::PsramDefault) noexcept {
    if (buffer_extent.is_empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::size_t byte_len = buffer_extent.byte_size_rgb565();
    auto mem_res = system::SharedMemory::create(
        byte_len, placement, system::SharedMemoryFlags{system::SharedMemoryFlag::ZeroOnCommit});
    if (!mem_res.has_value()) {
      return foundation::unexpected(mem_res.error());
    }
    return adopt(std::move(mem_res).value(), buffer_extent, buffer_extent.width);
  }

  [[nodiscard]] static foundation::Expected<SharedPixelBuffer> adopt(
      system::SharedMemory memory_object, Size buffer_extent,
      std::uint16_t row_stride_pixels = 0U) noexcept {
    const std::uint16_t stride =
        (row_stride_pixels == 0U) ? buffer_extent.width : row_stride_pixels;
    if (buffer_extent.is_empty() || stride < buffer_extent.width) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::size_t required_bytes =
        (static_cast<std::size_t>(buffer_extent.height - 1U) * static_cast<std::size_t>(stride) +
         static_cast<std::size_t>(buffer_extent.width)) *
        sizeof(ColorRgb565);
    if (memory_object.size_bytes() < required_bytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    auto map_res = system::MemoryMappedRegion::map(
        memory_object, system::MapProtection::read_write(), 0U, required_bytes);
    if (!map_res.has_value()) {
      return foundation::unexpected(map_res.error());
    }
    SharedPixelBuffer out{};
    out.shared_memory_ = std::move(memory_object);
    out.mapping_ = std::move(map_res).value();
    out.extent_ = buffer_extent;
    out.stride_pixels_ = stride;
    return out;
  }

  [[nodiscard]] bool is_valid() const noexcept {
    return shared_memory_.is_valid() && mapping_.is_writable() && !extent_.is_empty();
  }
  [[nodiscard]] explicit operator bool() const noexcept { return is_valid(); }

  [[nodiscard]] Size extent() const noexcept { return extent_; }
  [[nodiscard]] std::uint16_t stride_pixels() const noexcept { return stride_pixels_; }
  [[nodiscard]] const system::SharedMemory& shared_memory() const noexcept {
    return shared_memory_;
  }

  [[nodiscard]] PixelBuffer view() noexcept {
    if (!is_valid()) {
      return PixelBuffer{};
    }
    auto span_res = mapping_.as_span<ColorRgb565>(0U);
    if (!span_res.has_value()) {
      return PixelBuffer{};
    }
    return PixelBuffer{span_res.value().data(), extent_.width, extent_.height, stride_pixels_};
  }

  [[nodiscard]] ConstPixelBuffer const_view() const noexcept {
    if (!shared_memory_.is_valid() || !mapping_.is_readable() || extent_.is_empty()) {
      return ConstPixelBuffer{};
    }
    auto span_res = mapping_.as_span<const ColorRgb565>(0U);
    if (!span_res.has_value()) {
      return ConstPixelBuffer{};
    }
    return ConstPixelBuffer{span_res.value().data(), extent_.width, extent_.height, stride_pixels_};
  }

  // Zero-scrubs the underlying shared framebuffer using volatile stores + a compiler barrier so
  // dead-store elimination can never elide PIN/TOTP/Vault pixel scrubbing on lock or teardown.
  void scrub_zero() noexcept {
    std::span<std::uint8_t> raw_bytes = mapping_.bytes();
    if (!raw_bytes.empty()) {
      volatile std::uint8_t* dst = raw_bytes.data();
      for (std::size_t i = 0U; i < raw_bytes.size(); ++i) {
        dst[i] = 0U;
      }
      std::atomic_signal_fence(std::memory_order_seq_cst);
    }
  }

 private:
  system::SharedMemory shared_memory_{};
  system::MemoryMappedRegion mapping_{};
  Size extent_{};
  std::uint16_t stride_pixels_{0U};
};

}  // namespace gbx::api::graphics
