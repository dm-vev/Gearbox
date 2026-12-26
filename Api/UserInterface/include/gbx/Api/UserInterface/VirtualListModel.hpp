/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — World1 Public API
 * Module: GbxApiUserInterface
 * File:   VirtualListModel.hpp
 *
 * Zero-allocation adapter interface supplying row data on demand to ListView.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Graphics/Size.hpp"
#include "gbx/Api/Graphics/TextMetrics.hpp"
#include "gbx/Foundation/StaticString.hpp"

namespace gbx::api::user_interface {

// Stack-allocated descriptor filled on demand for ONLY the ~5..10 visible rows on the 320x240
// viewport, keeping PSRAM consumption O(1) across 10,000+ Telegram, Mail, RSS, Mesh, or SD rows.
struct VirtualListRow {
  foundation::StaticString<63U> title{};
  foundation::StaticString<79U> subtitle{};
  foundation::StaticString<19U> trailing_metadata{};  // Time, size, or `-84 dBm` at x=313
  foundation::StaticString<7U> protocol_pill{};       // Optional `"MC"` / `"MT"` / `"↑"` pill

  std::uint16_t unread_count{0U};
  bool unread_dot{false};
  bool checked{false};          // Persistent checkmark (`DESIGN_SYSTEM.md` §5 `Выбрано`)
  bool enabled{true};           // Disabled rows dim & show reason
  bool section_header{false};   // Non-selectable 20px section divider row
  graphics::TextEllipsisMode title_ellipsis{graphics::TextEllipsisMode::End};

  std::span<const std::uint8_t> icon_mask_1bit{};
  graphics::Size icon_extent{28U, 26U};

  void reset() noexcept {
    title.clear();
    subtitle.clear();
    trailing_metadata.clear();
    protocol_pill.clear();
    unread_count = 0U;
    unread_dot = false;
    checked = false;
    enabled = true;
    section_header = false;
    title_ellipsis = graphics::TextEllipsisMode::End;
    icon_mask_1bit = {};
    icon_extent = graphics::Size{28U, 26U};
  }
};

// Pure O(1)-RAM virtualized list data source interface.
// Implementations read from SD-backed indexes, ring buffers, or fixed arrays on demand during
// `ListView::paint` without materializing off-screen rows in memory.
class IVirtualListModel {
 public:
  IVirtualListModel() noexcept = default;
  IVirtualListModel(const IVirtualListModel&) = delete;
  IVirtualListModel& operator=(const IVirtualListModel&) = delete;
  virtual ~IVirtualListModel() noexcept = default;

  [[nodiscard]] virtual std::size_t row_count() const noexcept = 0;

  // Populates `out_row` for `[0, row_count())`. Returns `false` if unavailable/out-of-range.
  [[nodiscard]] virtual bool fetch_row(std::size_t row_index,
                                       VirtualListRow& out_row) const noexcept = 0;

  // DESIGN_SYSTEM.md §6: "Для пустого списка объяснить причину и предложить действие."
  [[nodiscard]] virtual std::string_view empty_reason() const noexcept { return "Список пуст"; }

  [[nodiscard]] virtual std::string_view empty_action_prompt() const noexcept { return {}; }

  // DESIGN_SYSTEM.md §6: "Во время чтения SD оставить старое содержимое с пометкой «Обновление»."
  [[nodiscard]] virtual bool is_updating_in_background() const noexcept { return false; }
};

// Zero-heap convenience adapter wrapping any `std::span<const Item>` + stateless/lambda row binder
// as an `IVirtualListModel`.
template <typename ItemType, typename RowPopulator>
class SpanVirtualListModel final : public IVirtualListModel {
 public:
  constexpr SpanVirtualListModel(std::span<const ItemType> items_span, RowPopulator binder,
                                 std::string_view empty_text = "Список пуст") noexcept
      : items_(items_span), populator_(binder), empty_reason_(empty_text) {}

  constexpr void set_items(std::span<const ItemType> items_span) noexcept { items_ = items_span; }

  [[nodiscard]] std::size_t row_count() const noexcept override { return items_.size(); }

  [[nodiscard]] bool fetch_row(std::size_t row_index,
                               VirtualListRow& out_row) const noexcept override {
    if (row_index >= items_.size()) {
      return false;
    }
    out_row.reset();
    populator_(row_index, items_[row_index], out_row);
    return true;
  }

  [[nodiscard]] std::string_view empty_reason() const noexcept override { return empty_reason_; }

 private:
  std::span<const ItemType> items_{};
  RowPopulator populator_;
  std::string_view empty_reason_{};
};

}  // namespace gbx::api::user_interface
