/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiStorage
 * File:   MemoryMappedFile.hpp
 *
 * Layer 2 VFS file, directory, path, locking, and key-value storage API header for memory mapped file.
 * Primary types: FileMappingMode, PagerAccessAdvice, AlignedMappingWindow, MemoryMappedFile.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/FileAttributes.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Api/System/MemoryMappedRegion.hpp"
#include "gbx/Api/System/SharedMemory.hpp"
#include "gbx/Foundation/CheckedMath.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::storage {

enum class FileMappingMode : std::uint8_t {
  ReadOnlyDemandPaged = 0,  // Zero-copy evictable VFS pager window (ROMs, EPUB/FB2, map tiles)
  CopyOnWritePrivate = 1,   // Private dirty pages in PSRAM without modifying underlying file
};

enum class PagerAccessAdvice : std::uint8_t {
  Normal = 0,
  SequentialReadAhead = 1,
  RandomTileLookup = 2,
  PrefetchNow = 3,
  ReleaseCleanPages = 4,
};

// Pre-validated 64 KB ESP32-S3 External Memory MMU window geometry supporting 64-bit file offsets
// (`> 4 GiB` exFAT archives) while preventing 32-bit `std::size_t` wrap-around.
struct AlignedMappingWindow {
  std::uint64_t aligned_file_offset_bytes{0ULL};
  std::size_t subpage_offset_bytes{0U};
  std::size_t logical_length_bytes{0U};
  std::size_t aligned_map_bytes{0U};
};

class MemoryMappedFile;

// Move-only RAII residency guard pinning `[vmo_offset, vmo_offset + length)` in physical PSRAM
// frames across the kernel Call Gate so zero-copy reads on `bytes()` cannot trigger synchronous
// `LoadStoreError` hardware faults if the user surprise-removes the microSD card mid-access.
class PinnedFileRange {
 public:
  PinnedFileRange() noexcept = default;

  PinnedFileRange(system::BorrowedHandle backing_vmo, std::size_t vmo_offset_bytes,
                  std::span<const std::uint8_t> resident_bytes) noexcept
      : vmo_handle_(backing_vmo),
        vmo_offset_bytes_(vmo_offset_bytes),
        resident_span_(resident_bytes) {}

  PinnedFileRange(const PinnedFileRange&) = delete;
  PinnedFileRange& operator=(const PinnedFileRange&) = delete;

  PinnedFileRange(PinnedFileRange&& other) noexcept
      : vmo_handle_(std::exchange(other.vmo_handle_, system::BorrowedHandle::invalid())),
        vmo_offset_bytes_(std::exchange(other.vmo_offset_bytes_, 0U)),
        resident_span_(std::exchange(other.resident_span_, std::span<const std::uint8_t>{})) {}

  PinnedFileRange& operator=(PinnedFileRange&& other) noexcept {
    if (this != &other) {
      (void)unpin();
      vmo_handle_ = std::exchange(other.vmo_handle_, system::BorrowedHandle::invalid());
      vmo_offset_bytes_ = std::exchange(other.vmo_offset_bytes_, 0U);
      resident_span_ = std::exchange(other.resident_span_, std::span<const std::uint8_t>{});
    }
    return *this;
  }

  ~PinnedFileRange() noexcept { (void)unpin(); }

  [[nodiscard]] bool is_pinned() const noexcept { return vmo_handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_pinned(); }

  [[nodiscard]] std::span<const std::uint8_t> bytes() const noexcept { return resident_span_; }
  [[nodiscard]] std::size_t size_bytes() const noexcept { return resident_span_.size(); }

  template <typename StructType>
  requires(std::is_trivially_copyable_v<StructType>)
  [[nodiscard]] foundation::Expected<const StructType*> view_struct(
      std::size_t byte_offset = 0U) const noexcept {
    if (!is_pinned()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    if (!foundation::range_within_bounds(byte_offset, sizeof(StructType), resident_span_.size())) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    const std::uint8_t* const ptr = resident_span_.data() + byte_offset;
    if ((reinterpret_cast<std::uintptr_t>(ptr) % alignof(StructType)) != 0U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidAlignment});
    }
    return reinterpret_cast<const StructType*>(ptr);
  }

  foundation::Status unpin() noexcept;

 private:
  system::BorrowedHandle vmo_handle_{};
  std::size_t vmo_offset_bytes_{0U};
  std::span<const std::uint8_t> resident_span_{};
};

// Move-only RAII zero-copy demand-paged file mapping backed by the kernel VFS pager and
// 64 KB ESP32-S3 MMU frames. Supports sliding 64 KB-aligned sub-windows over multi-hundred-MB or
// `> 4 GiB` exFAT archives within the 32 MB ESP32-S3 External Memory MMU aperture, plus fault-safe
// `pin_range` and `read_checked` operations surviving microSD surprise removal under `-fno-exceptions`.
class MemoryMappedFile {
 public:
  static constexpr std::size_t kMmuPageAlignmentBytes = 65536U;
  static constexpr std::size_t kMaxEsp32S3ExternalMapWindowBytes = 32U * 1024U * 1024U;

  // Pure `constexpr` 64 KB-aligned MMU mapping geometry calculator with 64-bit file offset and
  // 32-bit `std::size_t` overflow validation.
  [[nodiscard]] static constexpr foundation::Status try_compute_aligned_window(
      std::uint64_t requested_file_offset_bytes, std::size_t requested_length_bytes,
      AlignedMappingWindow& out_window,
      std::size_t max_window_bytes = kMaxEsp32S3ExternalMapWindowBytes) noexcept {
    if (requested_length_bytes == 0U || max_window_bytes == 0U) {
      return foundation::StatusCode::InvalidArgument;
    }
    const auto len64 = static_cast<std::uint64_t>(requested_length_bytes);
    if (requested_file_offset_bytes > (std::numeric_limits<std::uint64_t>::max() - len64)) {
      return foundation::StatusCode::OutOfRange;
    }

    constexpr std::uint64_t kPageMask = static_cast<std::uint64_t>(kMmuPageAlignmentBytes - 1U);
    const std::uint64_t aligned_base = requested_file_offset_bytes & ~kPageMask;
    const auto subpage_off =
        static_cast<std::size_t>(requested_file_offset_bytes - aligned_base);

    if (requested_length_bytes > (std::numeric_limits<std::size_t>::max() - subpage_off)) {
      return foundation::StatusCode::OutOfRange;
    }
    const std::size_t unaligned_span = subpage_off + requested_length_bytes;
    constexpr std::size_t kSizePageMask = kMmuPageAlignmentBytes - 1U;
    if (unaligned_span > (std::numeric_limits<std::size_t>::max() - kSizePageMask)) {
      return foundation::StatusCode::OutOfRange;
    }
    const std::size_t aligned_span = (unaligned_span + kSizePageMask) & ~kSizePageMask;
    if (aligned_span > max_window_bytes) {
      return foundation::StatusCode::OutOfRange;
    }
    if (aligned_base >
        (std::numeric_limits<std::uint64_t>::max() - static_cast<std::uint64_t>(aligned_span))) {
      return foundation::StatusCode::OutOfRange;
    }

    out_window.aligned_file_offset_bytes = aligned_base;
    out_window.subpage_offset_bytes = subpage_off;
    out_window.logical_length_bytes = requested_length_bytes;
    out_window.aligned_map_bytes = aligned_span;
    return foundation::Status::ok();
  }

  // Computes a 64 KB-aligned MMU mapping envelope around `[requested_file_offset_bytes,
  // requested_file_offset_bytes + requested_length_bytes)` with 64-bit file offset and 32-bit
  // `std::size_t` overflow checks.
  [[nodiscard]] static foundation::Expected<AlignedMappingWindow> compute_aligned_window(
      std::uint64_t requested_file_offset_bytes, std::size_t requested_length_bytes,
      std::size_t max_window_bytes = kMaxEsp32S3ExternalMapWindowBytes) noexcept {
    AlignedMappingWindow geom{};
    const foundation::Status st = try_compute_aligned_window(
        requested_file_offset_bytes, requested_length_bytes, geom, max_window_bytes);
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return geom;
  }

  MemoryMappedFile() noexcept = default;

  MemoryMappedFile(system::SharedMemory backing_vmo, system::MemoryMappedRegion mapped_window,
                   std::size_t subpage_offset, std::size_t logical_length,
                   FileMappingMode mapping_mode, MediaGeneration generation,
                   std::uint64_t logical_file_offset = 0ULL,
                   system::BorrowedHandle source_file = system::BorrowedHandle::invalid()) noexcept
      : backing_memory_(std::move(backing_vmo)),
        region_(std::move(mapped_window)),
        source_file_handle_(source_file),
        logical_file_offset_bytes_(logical_file_offset),
        aligned_window_file_offset_bytes_(
            (logical_file_offset >= static_cast<std::uint64_t>(subpage_offset))
                ? (logical_file_offset - static_cast<std::uint64_t>(subpage_offset))
                : 0ULL),
        subpage_offset_bytes_(subpage_offset),
        logical_length_bytes_(logical_length),
        mode_(mapping_mode),
        media_generation_(generation) {}

  MemoryMappedFile(const MemoryMappedFile&) = delete;
  MemoryMappedFile& operator=(const MemoryMappedFile&) = delete;

  MemoryMappedFile(MemoryMappedFile&& other) noexcept
      : backing_memory_(std::move(other.backing_memory_)),
        region_(std::move(other.region_)),
        source_file_handle_(
            std::exchange(other.source_file_handle_, system::BorrowedHandle::invalid())),
        logical_file_offset_bytes_(std::exchange(other.logical_file_offset_bytes_, 0ULL)),
        aligned_window_file_offset_bytes_(
            std::exchange(other.aligned_window_file_offset_bytes_, 0ULL)),
        subpage_offset_bytes_(std::exchange(other.subpage_offset_bytes_, 0U)),
        logical_length_bytes_(std::exchange(other.logical_length_bytes_, 0U)),
        mode_(other.mode_),
        media_generation_(other.media_generation_) {}

  MemoryMappedFile& operator=(MemoryMappedFile&& other) noexcept {
    if (this != &other) {
      (void)unmap();
      backing_memory_ = std::move(other.backing_memory_);
      region_ = std::move(other.region_);
      source_file_handle_ =
          std::exchange(other.source_file_handle_, system::BorrowedHandle::invalid());
      logical_file_offset_bytes_ = std::exchange(other.logical_file_offset_bytes_, 0ULL);
      aligned_window_file_offset_bytes_ =
          std::exchange(other.aligned_window_file_offset_bytes_, 0ULL);
      subpage_offset_bytes_ = std::exchange(other.subpage_offset_bytes_, 0U);
      logical_length_bytes_ = std::exchange(other.logical_length_bytes_, 0U);
      mode_ = other.mode_;
      media_generation_ = other.media_generation_;
    }
    return *this;
  }

  ~MemoryMappedFile() noexcept { (void)unmap(); }

  // Maps `[file_offset_bytes, file_offset_bytes + length_bytes)` read-only via the VFS pager.
  // Passing `length_bytes == 0` maps from `file_offset_bytes` through end-of-file (failing with
  // `OutOfRange` if the remaining file exceeds the 32-bit ESP32-S3 MMU window).
  [[nodiscard]] static foundation::Expected<MemoryMappedFile> map_read_only(
      const File& open_file,
      std::uint64_t file_offset_bytes = 0ULL,
      std::size_t length_bytes = 0U) noexcept {
    if (length_bytes != 0U) {
      const auto geom = compute_aligned_window(file_offset_bytes, length_bytes);
      if (!geom.has_value()) {
        return foundation::unexpected(geom.error());
      }
    }
    return create_mapping_raw(open_file.handle(), file_offset_bytes, length_bytes,
                              FileMappingMode::ReadOnlyDemandPaged);
  }

  // Maps a private Copy-on-Write view where mutations allocate private PSRAM pages without
  // writing back to the underlying SD/Flash file.
  [[nodiscard]] static foundation::Expected<MemoryMappedFile> map_copy_on_write(
      const File& open_file,
      std::uint64_t file_offset_bytes = 0ULL,
      std::size_t length_bytes = 0U) noexcept {
    if (length_bytes != 0U) {
      const auto geom = compute_aligned_window(file_offset_bytes, length_bytes);
      if (!geom.has_value()) {
        return foundation::unexpected(geom.error());
      }
    }
    return create_mapping_raw(open_file.handle(), file_offset_bytes, length_bytes,
                              FileMappingMode::CopyOnWritePrivate);
  }

  // Maps an explicit bounded 64 KB-aligned sub-window `[file_offset_bytes, file_offset_bytes +
  // length_bytes)` (`length_bytes > 0`) for index or payload subranges inside multi-hundred-MB or
  // `> 4 GiB` exFAT archives on 32-bit ESP32-S3.
  [[nodiscard]] static foundation::Expected<MemoryMappedFile> map_window(
      const File& open_file, std::uint64_t file_offset_bytes, std::size_t length_bytes,
      FileMappingMode mapping_mode = FileMappingMode::ReadOnlyDemandPaged,
      std::size_t max_window_bytes = kMaxEsp32S3ExternalMapWindowBytes) noexcept {
    const auto geom = compute_aligned_window(file_offset_bytes, length_bytes, max_window_bytes);
    if (!geom.has_value()) {
      return foundation::unexpected(geom.error());
    }
    return create_mapping_raw(open_file.handle(), file_offset_bytes, length_bytes, mapping_mode);
  }

  // Slides this mapping to a new 64 KB-aligned sub-window `[new_file_offset_bytes,
  // new_file_offset_bytes + new_length_bytes)` on the same open file without changing `mode()`.
  [[nodiscard]] foundation::Status remap_window(
      std::uint64_t new_file_offset_bytes, std::size_t new_length_bytes,
      std::size_t max_window_bytes = kMaxEsp32S3ExternalMapWindowBytes) noexcept {
    if (!source_file_handle_.is_valid()) {
      return foundation::StatusCode::InvalidHandle;
    }
    const auto geom =
        compute_aligned_window(new_file_offset_bytes, new_length_bytes, max_window_bytes);
    if (!geom.has_value()) {
      return geom.error();
    }
    if (is_mapped() && logical_file_offset_bytes_ == new_file_offset_bytes &&
        logical_length_bytes_ == new_length_bytes) {
      return foundation::Status::ok();
    }
    auto replacement =
        create_mapping_raw(source_file_handle_, new_file_offset_bytes, new_length_bytes, mode_);
    if (!replacement.has_value()) {
      return replacement.error();
    }
    *this = std::move(replacement.value());
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status remap_window(
      const File& open_file, std::uint64_t new_file_offset_bytes, std::size_t new_length_bytes,
      std::size_t max_window_bytes = kMaxEsp32S3ExternalMapWindowBytes) noexcept {
    if (!open_file.is_open()) {
      return foundation::StatusCode::InvalidHandle;
    }
    const auto geom =
        compute_aligned_window(new_file_offset_bytes, new_length_bytes, max_window_bytes);
    if (!geom.has_value()) {
      return geom.error();
    }
    auto replacement =
        create_mapping_raw(open_file.handle(), new_file_offset_bytes, new_length_bytes, mode_);
    if (!replacement.has_value()) {
      return replacement.error();
    }
    *this = std::move(replacement.value());
    return foundation::Status::ok();
  }

  [[nodiscard]] bool is_mapped() const noexcept {
    if (!region_.is_valid()) {
      return false;
    }
    const auto required_end =
        foundation::checked_add(subpage_offset_bytes_, logical_length_bytes_);
    return required_end.has_value() && required_end.value() <= region_.size_bytes();
  }
  [[nodiscard]] explicit operator bool() const noexcept { return is_mapped(); }

  [[nodiscard]] std::uint64_t file_offset() const noexcept { return logical_file_offset_bytes_; }
  [[nodiscard]] std::uint64_t aligned_window_file_offset() const noexcept {
    return aligned_window_file_offset_bytes_;
  }
  [[nodiscard]] std::size_t subpage_offset_bytes() const noexcept { return subpage_offset_bytes_; }
  [[nodiscard]] std::size_t size_bytes() const noexcept { return logical_length_bytes_; }
  [[nodiscard]] std::size_t mapped_aperture_bytes() const noexcept { return region_.size_bytes(); }
  [[nodiscard]] FileMappingMode mode() const noexcept { return mode_; }
  [[nodiscard]] MediaGeneration media_generation() const noexcept { return media_generation_; }
  [[nodiscard]] system::BorrowedHandle shared_memory_handle() const noexcept {
    return backing_memory_.handle();
  }

  [[nodiscard]] foundation::Optional<std::uint64_t> end_file_offset() const noexcept {
    return foundation::checked_add(logical_file_offset_bytes_,
                                   static_cast<std::uint64_t>(logical_length_bytes_));
  }

  // Returns true if the 64-bit file range `[abs_file_offset_bytes, abs_file_offset_bytes +
  // length_bytes)` lies completely inside the currently mapped sub-window.
  [[nodiscard]] bool contains_file_range(std::uint64_t abs_file_offset_bytes,
                                         std::size_t length_bytes) const noexcept {
    if (!is_mapped() || abs_file_offset_bytes < logical_file_offset_bytes_) {
      return false;
    }
    const auto req_end =
        foundation::checked_add(abs_file_offset_bytes, static_cast<std::uint64_t>(length_bytes));
    const auto win_end = end_file_offset();
    return req_end.has_value() && win_end.has_value() && req_end.value() <= win_end.value();
  }

  [[nodiscard]] std::span<const std::uint8_t> const_bytes() const noexcept {
    if (!is_mapped()) {
      return {};
    }
    const auto raw_window = region_.const_bytes();
    const auto required_end =
        foundation::checked_add(subpage_offset_bytes_, logical_length_bytes_);
    if (!required_end.has_value() || raw_window.size() < required_end.value()) {
      return {};
    }
    return raw_window.subspan(subpage_offset_bytes_, logical_length_bytes_);
  }

  [[nodiscard]] std::span<const std::uint8_t> bytes() const noexcept { return const_bytes(); }

  // Mutable byte view available only when mapped with `FileMappingMode::CopyOnWritePrivate`.
  [[nodiscard]] std::span<std::uint8_t> mutable_bytes() noexcept {
    if (!is_mapped() || mode_ != FileMappingMode::CopyOnWritePrivate) {
      return {};
    }
    const auto raw_window = region_.bytes();
    const auto required_end =
        foundation::checked_add(subpage_offset_bytes_, logical_length_bytes_);
    if (!required_end.has_value() || raw_window.size() < required_end.value()) {
      return {};
    }
    return raw_window.subspan(subpage_offset_bytes_, logical_length_bytes_);
  }

  [[nodiscard]] std::string_view as_string_view() const noexcept {
    const auto span_bytes = const_bytes();
    return std::string_view{reinterpret_cast<const char*>(span_bytes.data()), span_bytes.size()};
  }

  [[nodiscard]] foundation::Expected<std::span<const std::uint8_t>> slice(
      std::size_t offset_bytes, std::size_t length_bytes) const noexcept {
    if (!is_mapped()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    const auto all = const_bytes();
    if (!foundation::range_within_bounds(offset_bytes, length_bytes, all.size())) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    return all.subspan(offset_bytes, length_bytes);
  }

  // Zero-copy slice addressed by 64-bit absolute file offset within the active sub-window.
  [[nodiscard]] foundation::Expected<std::span<const std::uint8_t>> slice_at_file_offset(
      std::uint64_t abs_file_offset_bytes, std::size_t length_bytes) const noexcept {
    if (!contains_file_range(abs_file_offset_bytes, length_bytes)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    const auto rel_offset =
        static_cast<std::size_t>(abs_file_offset_bytes - logical_file_offset_bytes_);
    return slice(rel_offset, length_bytes);
  }

  // Bounds-checked and alignment-checked zero-copy typed header/record pointer access.
  template <typename StructType>
  requires(std::is_trivially_copyable_v<StructType>)
  [[nodiscard]] foundation::Expected<const StructType*> view_struct(
      std::size_t byte_offset = 0U) const noexcept {
    const auto sub = slice(byte_offset, sizeof(StructType));
    if (!sub.has_value()) {
      return foundation::unexpected(sub.error());
    }
    const auto addr = reinterpret_cast<std::uintptr_t>(sub.value().data());
    if ((addr % alignof(StructType)) != 0U) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidAlignment});
    }
    return reinterpret_cast<const StructType*>(sub.value().data());
  }

  // Fault-safe range residency pin: populates and locks backing PSRAM frames via the kernel Call
  // Gate before exposing a zero-copy `PinnedFileRange`, returning `StatusCode::MediaRemoved` /
  // `StatusCode::IoError` cleanly on microSD surprise removal instead of raising `LoadStoreError`.
  [[nodiscard]] foundation::Expected<PinnedFileRange> pin_range(
      std::size_t offset_bytes, std::size_t length_bytes) const noexcept {
    const auto sub = slice(offset_bytes, length_bytes);
    if (!sub.has_value()) {
      return foundation::unexpected(sub.error());
    }
    if (!backing_memory_.is_valid()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    const auto vmo_offset = compute_vmo_offset(offset_bytes);
    if (!vmo_offset.has_value()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    if (length_bytes > 0U) {
      const foundation::Status pin_st =
          pin_resident_range_raw(backing_memory_.handle(), vmo_offset.value(), length_bytes);
      if (!pin_st.is_ok()) {
        return foundation::unexpected(pin_st);
      }
    }
    return PinnedFileRange{backing_memory_.handle(), vmo_offset.value(), sub.value()};
  }

  [[nodiscard]] foundation::Expected<PinnedFileRange> pin_range_at_file_offset(
      std::uint64_t abs_file_offset_bytes, std::size_t length_bytes) const noexcept {
    if (!contains_file_range(abs_file_offset_bytes, length_bytes)) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfRange});
    }
    const auto rel_offset =
        static_cast<std::size_t>(abs_file_offset_bytes - logical_file_offset_bytes_);
    return pin_range(rel_offset, length_bytes);
  }

  // Fault-safe Call-Gate copy from the backing pager VMO into `destination`. Survives removable
  // microSD surprise removal under `-fno-exceptions` by returning `StatusCode::MediaRemoved`
  // rather than dereferencing an unpopulated user-mode virtual page.
  [[nodiscard]] foundation::Status read_checked(
      std::size_t offset_bytes, std::span<std::uint8_t> destination) const noexcept {
    if (!is_mapped()) {
      return foundation::StatusCode::InvalidState;
    }
    if (!backing_memory_.is_valid()) {
      return foundation::StatusCode::InvalidHandle;
    }
    if (!foundation::range_within_bounds(offset_bytes, destination.size(), logical_length_bytes_)) {
      return foundation::StatusCode::OutOfRange;
    }
    if (destination.empty()) {
      return foundation::Status::ok();
    }
    const auto vmo_offset = compute_vmo_offset(offset_bytes);
    if (!vmo_offset.has_value()) {
      return foundation::StatusCode::OutOfRange;
    }
    return backing_memory_.read_bytes(vmo_offset.value(), destination);
  }

  [[nodiscard]] foundation::Status read_checked_at_file_offset(
      std::uint64_t abs_file_offset_bytes, std::span<std::uint8_t> destination) const noexcept {
    if (!contains_file_range(abs_file_offset_bytes, destination.size())) {
      return foundation::StatusCode::OutOfRange;
    }
    const auto rel_offset =
        static_cast<std::size_t>(abs_file_offset_bytes - logical_file_offset_bytes_);
    return read_checked(rel_offset, destination);
  }

  template <typename StructType>
  requires(std::is_trivially_copyable_v<StructType>)
  [[nodiscard]] foundation::Expected<StructType> read_struct_checked(
      std::size_t byte_offset = 0U) const noexcept {
    StructType out{};
    const foundation::Status st = read_checked(
        byte_offset,
        std::span<std::uint8_t>{reinterpret_cast<std::uint8_t*>(&out), sizeof(StructType)});
    if (!st.is_ok()) {
      return foundation::unexpected(st);
    }
    return out;
  }

  // Hints the VFS demand pager to prefetch upcoming 64 KB clusters or evict clean cold pages.
  [[nodiscard]] foundation::Status advise(
      PagerAccessAdvice advice,
      std::size_t subrange_offset_bytes = 0U,
      std::size_t subrange_length_bytes = 0U) const noexcept;

  foundation::Status unmap() noexcept {
    source_file_handle_ = system::BorrowedHandle::invalid();
    logical_file_offset_bytes_ = 0ULL;
    aligned_window_file_offset_bytes_ = 0ULL;
    subpage_offset_bytes_ = 0U;
    logical_length_bytes_ = 0U;
    const foundation::Status region_st = region_.unmap();
    (void)backing_memory_.release_handle().reset();
    return region_st;
  }

  [[nodiscard]] static foundation::Status pin_resident_range_raw(
      system::BorrowedHandle vmo_handle, std::size_t vmo_offset_bytes,
      std::size_t length_bytes) noexcept;

  [[nodiscard]] static foundation::Status unpin_resident_range_raw(
      system::BorrowedHandle vmo_handle, std::size_t vmo_offset_bytes,
      std::size_t length_bytes) noexcept;

 private:
  [[nodiscard]] foundation::Optional<std::size_t> compute_vmo_offset(
      std::size_t logical_offset_bytes) const noexcept {
    const auto within_region = foundation::checked_add(subpage_offset_bytes_, logical_offset_bytes);
    if (!within_region.has_value()) {
      return foundation::kNullOpt;
    }
    return foundation::checked_add(region_.object_offset_bytes(), within_region.value());
  }

  [[nodiscard]] static foundation::Expected<MemoryMappedFile> create_mapping_raw(
      system::BorrowedHandle open_file, std::uint64_t file_offset_bytes, std::size_t length_bytes,
      FileMappingMode mapping_mode) noexcept;

  system::SharedMemory backing_memory_{};
  system::MemoryMappedRegion region_{};
  system::BorrowedHandle source_file_handle_{};
  std::uint64_t logical_file_offset_bytes_{0ULL};
  std::uint64_t aligned_window_file_offset_bytes_{0ULL};
  std::size_t subpage_offset_bytes_{0U};
  std::size_t logical_length_bytes_{0U};
  FileMappingMode mode_{FileMappingMode::ReadOnlyDemandPaged};
  MediaGeneration media_generation_{};
};

inline foundation::Status PinnedFileRange::unpin() noexcept {
  if (!vmo_handle_.is_valid()) {
    return foundation::Status::ok();
  }
  const system::BorrowedHandle target =
      std::exchange(vmo_handle_, system::BorrowedHandle::invalid());
  const std::size_t off = std::exchange(vmo_offset_bytes_, 0U);
  const std::size_t len = resident_span_.size();
  resident_span_ = std::span<const std::uint8_t>{};
  if (len == 0U) {
    return foundation::Status::ok();
  }
  return MemoryMappedFile::unpin_resident_range_raw(target, off, len);
}

namespace detail::mmap_checks {
consteval bool verify_aligned_window_geometry() noexcept {
  AlignedMappingWindow w0{};
  if (!MemoryMappedFile::try_compute_aligned_window(0ULL, 4096U, w0).is_ok() ||
      w0.aligned_map_bytes != 65536U) {
    return false;
  }
  AlignedMappingWindow w1{};
  if (!MemoryMappedFile::try_compute_aligned_window(70000ULL, 8192U, w1).is_ok() ||
      w1.aligned_file_offset_bytes != 65536ULL || w1.subpage_offset_bytes != 4464U) {
    return false;
  }
  // >4 GiB exFAT 64-bit archive offset alignment without 32-bit truncation:
  AlignedMappingWindow w2{};
  constexpr std::uint64_t kFiveGiB = 5ULL * 1024ULL * 1024ULL * 1024ULL;
  if (!MemoryMappedFile::try_compute_aligned_window(kFiveGiB + 1024ULL, 65536U, w2).is_ok() ||
      w2.aligned_file_offset_bytes != kFiveGiB || w2.subpage_offset_bytes != 1024U ||
      w2.aligned_map_bytes != 131072U) {
    return false;
  }
  AlignedMappingWindow w_overflow{};
  if (MemoryMappedFile::try_compute_aligned_window(
          0ULL, MemoryMappedFile::kMaxEsp32S3ExternalMapWindowBytes + 1U, w_overflow)
          .is_ok()) {
    return false;
  }
  if (MemoryMappedFile::try_compute_aligned_window(
          std::numeric_limits<std::uint64_t>::max() - 16ULL, 64U, w_overflow)
          .is_ok()) {
    return false;
  }
  return true;
}
}  // namespace detail::mmap_checks

static_assert(detail::mmap_checks::verify_aligned_window_geometry());

}  // namespace gbx::api::storage
