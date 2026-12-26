/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   ScreenStack.hpp
 *
 * Bounded navigation stack managing active screens and back-button transitions.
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

#include "gbx/Api/UserInterface/Widget.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Hash.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::user_interface {

struct ScreenIdTag {};
using ScreenId = foundation::StrongId<ScreenIdTag, std::uint16_t>;

// Per-level navigation state preserved across `Home -> App -> List -> Object -> Editor` drill-down
// AND serialized across `SYS_SUSPEND` into `/sd/sys/state/<app_id>.bin` (DESIGN_SYSTEM.md §1:
// "На каждом уровне хранить идентификатор выбранной строки, верхнюю строку, вкладку и позицию
// курсора... Переход по уведомлению или из Mesh на карту оставляет обратный путь к источнику").
struct ScreenNavigationEntry {
  ScreenId screen_id{};
  WidgetId focused_widget_id{};
  std::uint32_t selected_row_index{0U};
  std::uint32_t top_visible_row_index{0U};
  std::uint8_t active_tab_index{0U};
  std::uint32_t caret_byte_offset{0U};
  std::uint64_t selected_entity_key{0U};
  // Optional cross-app return breadcrumb (e.g. `"mesh"` when jumping from a Mesh node to Maps).
  foundation::StaticString<23U> origin_return_app_id{};

  [[nodiscard]] constexpr bool operator==(const ScreenNavigationEntry&) const noexcept = default;
};

// Deterministic bounded push/pop screen navigation stack (`kMaxDepth = 8`) with versioned,
// checksummed binary checkpoint serialization for SD state hibernation (`SYS_SUSPEND`).
class ScreenStack {
 public:
  static constexpr std::size_t kMaxDepth = 8U;
  static constexpr std::uint32_t kCheckpointMagic = 0x53534247U;  // 'G','B','S','S'
  static constexpr std::uint16_t kCheckpointSchemaVersion = 1U;
  static constexpr std::size_t kSerializedHeaderBytes = 16U;
  static constexpr std::size_t kSerializedEntryBytes = 52U;
  static constexpr std::size_t kMaxCheckpointBytes =
      kSerializedHeaderBytes + (kMaxDepth * kSerializedEntryBytes);

  constexpr ScreenStack() noexcept = default;

  constexpr void clear() noexcept { depth_ = 0U; }

  [[nodiscard]] constexpr bool empty() const noexcept { return depth_ == 0U; }
  [[nodiscard]] constexpr std::size_t depth() const noexcept { return depth_; }
  [[nodiscard]] constexpr bool can_go_back() const noexcept { return depth_ > 1U; }

  [[nodiscard]] foundation::Status push(const ScreenNavigationEntry& entry) noexcept {
    if (!entry.screen_id.is_valid()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (depth_ >= kMaxDepth) {
      return foundation::StatusCode::OutOfRange;
    }
    entries_[depth_++] = entry;
    return foundation::Status::ok();
  }

  // Pops one level (`Sym+Backspace` / Right soft-key `Назад`), returning the popped entry.
  [[nodiscard]] foundation::Optional<ScreenNavigationEntry> pop() noexcept {
    if (depth_ == 0U) {
      return foundation::kNullOpt;
    }
    --depth_;
    return entries_[depth_];
  }

  // Replaces the top screen entry in place without growing navigation depth.
  [[nodiscard]] foundation::Status replace_top(const ScreenNavigationEntry& replacement) noexcept {
    if (!replacement.screen_id.is_valid()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (depth_ == 0U) {
      entries_[0] = replacement;
      depth_ = 1U;
      return foundation::Status::ok();
    }
    entries_[depth_ - 1U] = replacement;
    return foundation::Status::ok();
  }

  [[nodiscard]] ScreenNavigationEntry* current() noexcept {
    return (depth_ > 0U) ? &entries_[depth_ - 1U] : nullptr;
  }

  [[nodiscard]] const ScreenNavigationEntry* current() const noexcept {
    return (depth_ > 0U) ? &entries_[depth_ - 1U] : nullptr;
  }

  [[nodiscard]] std::span<const ScreenNavigationEntry> entries() const noexcept {
    return std::span<const ScreenNavigationEntry>{entries_.data(), depth_};
  }

  // Convenience updater recording live ListView / TabStrip / TextField cursor positions onto top.
  bool update_current_positions(std::uint32_t selected_row, std::uint32_t top_row,
                                std::uint8_t active_tab = 0U, std::uint32_t caret_offset = 0U,
                                WidgetId focused_id = WidgetId::invalid()) noexcept {
    if (depth_ == 0U) {
      return false;
    }
    ScreenNavigationEntry& top = entries_[depth_ - 1U];
    top.selected_row_index = selected_row;
    top.top_visible_row_index = top_row;
    top.active_tab_index = active_tab;
    top.caret_byte_offset = caret_offset;
    if (focused_id.is_valid()) {
      top.focused_widget_id = focused_id;
    }
    return true;
  }

  // Serializes the entire navigation stack into a deterministic little-endian binary checkpoint
  // protected by a 64-bit FNV-1a integrity digest for `/sd/sys/state/<app_id>.bin`.
  [[nodiscard]] foundation::Expected<std::size_t> serialize_checkpoint(
      std::span<std::uint8_t> out_buffer, std::uint16_t app_state_version = 1U) const noexcept {
    const std::size_t total_bytes = kSerializedHeaderBytes + (depth_ * kSerializedEntryBytes);
    if (out_buffer.size() < total_bytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }

    const auto wr_u16 = [&](std::size_t off, std::uint16_t v) noexcept {
      out_buffer[off] = static_cast<std::uint8_t>(v & 0xFFU);
      out_buffer[off + 1U] = static_cast<std::uint8_t>((v >> 8U) & 0xFFU);
    };
    const auto wr_u32 = [&](std::size_t off, std::uint32_t v) noexcept {
      out_buffer[off] = static_cast<std::uint8_t>(v & 0xFFU);
      out_buffer[off + 1U] = static_cast<std::uint8_t>((v >> 8U) & 0xFFU);
      out_buffer[off + 2U] = static_cast<std::uint8_t>((v >> 16U) & 0xFFU);
      out_buffer[off + 3U] = static_cast<std::uint8_t>((v >> 24U) & 0xFFU);
    };
    const auto wr_u64 = [&](std::size_t off, std::uint64_t v) noexcept {
      wr_u32(off, static_cast<std::uint32_t>(v & 0xFFFFFFFFULL));
      wr_u32(off + 4U, static_cast<std::uint32_t>((v >> 32U) & 0xFFFFFFFFULL));
    };

    // Header `[0..16)`: magic(4), schema_ver(2), app_ver(2), depth(1), rsv(7 -> filled with digest low48+depth).
    wr_u32(0U, kCheckpointMagic);
    wr_u16(4U, kCheckpointSchemaVersion);
    wr_u16(6U, app_state_version);
    out_buffer[8U] = static_cast<std::uint8_t>(depth_);
    out_buffer[9U] = 0U;
    wr_u16(10U, 0U);
    wr_u32(12U, 0U);

    for (std::size_t i = 0U; i < depth_; ++i) {
      const std::size_t base = kSerializedHeaderBytes + (i * kSerializedEntryBytes);
      const ScreenNavigationEntry& e = entries_[i];
      wr_u16(base + 0U, e.screen_id.raw());
      out_buffer[base + 2U] = e.active_tab_index;
      const std::string_view origin_sv = e.origin_return_app_id.view();
      out_buffer[base + 3U] = static_cast<std::uint8_t>(origin_sv.size());
      wr_u32(base + 4U, e.focused_widget_id.raw());
      wr_u32(base + 8U, e.selected_row_index);
      wr_u32(base + 12U, e.top_visible_row_index);
      wr_u32(base + 16U, e.caret_byte_offset);
      wr_u64(base + 20U, e.selected_entity_key);
      for (std::size_t c = 0U; c < 24U; ++c) {
        out_buffer[base + 28U + c] =
            (c < origin_sv.size()) ? static_cast<std::uint8_t>(origin_sv[c]) : 0U;
      }
    }

    const std::uint64_t digest = foundation::hash_bytes_fnv1a_64(
        std::span<const std::uint8_t>{out_buffer.data() + kSerializedHeaderBytes,
                                      depth_ * kSerializedEntryBytes});
    wr_u32(12U, static_cast<std::uint32_t>((digest ^ (digest >> 32U)) & 0xFFFFFFFFULL));
    return total_bytes;
  }

  // Validates and restores a serialized checkpoint (`DESIGN_SYSTEM.md` §1: checks version & digest;
  // returns `CheckpointVersionMismatch` or `CheckpointCorrupt` on failure so caller can fall back
  // cleanly to `"Открыть заново"`).
  [[nodiscard]] foundation::Status restore_checkpoint(
      std::span<const std::uint8_t> blob,
      std::uint16_t expected_app_state_version = 1U) noexcept {
    if (blob.size() < kSerializedHeaderBytes) {
      return foundation::StatusCode::CheckpointCorrupt;
    }

    const auto rd_u16 = [&](std::size_t off) noexcept -> std::uint16_t {
      return static_cast<std::uint16_t>(static_cast<std::uint16_t>(blob[off]) |
                                        (static_cast<std::uint16_t>(blob[off + 1U]) << 8U));
    };
    const auto rd_u32 = [&](std::size_t off) noexcept -> std::uint32_t {
      return static_cast<std::uint32_t>(blob[off]) |
             (static_cast<std::uint32_t>(blob[off + 1U]) << 8U) |
             (static_cast<std::uint32_t>(blob[off + 2U]) << 16U) |
             (static_cast<std::uint32_t>(blob[off + 3U]) << 24U);
    };
    const auto rd_u64 = [&](std::size_t off) noexcept -> std::uint64_t {
      return static_cast<std::uint64_t>(rd_u32(off)) |
             (static_cast<std::uint64_t>(rd_u32(off + 4U)) << 32U);
    };

    if (rd_u32(0U) != kCheckpointMagic) {
      return foundation::StatusCode::CheckpointCorrupt;
    }
    if (rd_u16(4U) != kCheckpointSchemaVersion || rd_u16(6U) != expected_app_state_version) {
      return foundation::StatusCode::CheckpointVersionMismatch;
    }

    const std::size_t stored_depth = blob[8U];
    if (stored_depth > kMaxDepth) {
      return foundation::StatusCode::CheckpointCorrupt;
    }
    const std::size_t needed_bytes =
        kSerializedHeaderBytes + (stored_depth * kSerializedEntryBytes);
    if (blob.size() < needed_bytes) {
      return foundation::StatusCode::CheckpointCorrupt;
    }

    const std::uint64_t digest = foundation::hash_bytes_fnv1a_64(
        blob.subspan(kSerializedHeaderBytes, stored_depth * kSerializedEntryBytes));
    const auto expected_crc_fold =
        static_cast<std::uint32_t>((digest ^ (digest >> 32U)) & 0xFFFFFFFFULL);
    if (rd_u32(12U) != expected_crc_fold) {
      return foundation::StatusCode::CheckpointCorrupt;
    }

    std::array<ScreenNavigationEntry, kMaxDepth> decoded{};
    for (std::size_t i = 0U; i < stored_depth; ++i) {
      const std::size_t base = kSerializedHeaderBytes + (i * kSerializedEntryBytes);
      ScreenNavigationEntry& e = decoded[i];
      e.screen_id = ScreenId{rd_u16(base + 0U)};
      if (!e.screen_id.is_valid()) {
        return foundation::StatusCode::CheckpointCorrupt;
      }
      e.active_tab_index = blob[base + 2U];
      const std::size_t origin_len = blob[base + 3U];
      if (origin_len > 23U) {
        return foundation::StatusCode::CheckpointCorrupt;
      }
      e.focused_widget_id = WidgetId{rd_u32(base + 4U)};
      e.selected_row_index = rd_u32(base + 8U);
      e.top_visible_row_index = rd_u32(base + 12U);
      e.caret_byte_offset = rd_u32(base + 16U);
      e.selected_entity_key = rd_u64(base + 20U);
      if (origin_len > 0U) {
        const auto* chars = reinterpret_cast<const char*>(blob.data() + base + 28U);
        (void)e.origin_return_app_id.assign(std::string_view{chars, origin_len});
      }
    }

    entries_ = decoded;
    depth_ = stored_depth;
    return foundation::Status::ok();
  }

 private:
  std::array<ScreenNavigationEntry, kMaxDepth> entries_{};
  std::size_t depth_{0U};
};

}  // namespace gbx::api::user_interface
