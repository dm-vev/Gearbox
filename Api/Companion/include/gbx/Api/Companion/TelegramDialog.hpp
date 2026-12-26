/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   TelegramDialog.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for telegram dialog.
 * Primary types: TelegramDialogIdTag, DialogKind, TelegramDialog.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::companion {

struct TelegramDialogIdTag {};
using TelegramDialogId = foundation::StrongId<TelegramDialogIdTag, std::int64_t>;

enum class DialogKind : std::uint8_t {
  DirectUser = 0,
  Group = 1,
  Supergroup = 2,
  Channel = 3,
  SavedMessages = 4,
};

[[nodiscard]] constexpr std::string_view dialog_kind_label(DialogKind kind) noexcept {
  switch (kind) {
    case DialogKind::DirectUser:
      return "Direct";
    case DialogKind::Group:
      return "Group";
    case DialogKind::Supergroup:
      return "Supergroup";
    case DialogKind::Channel:
      return "Channel";
    case DialogKind::SavedMessages:
      return "Saved";
  }
  return "Unknown";
}

// Compact UTF-8 (Latin + Cyrillic) Telegram chat list row cached on `/sd/sys/cache/telegram/`
// for instant zero-latency QWERTY & trackball navigation while offline.
struct TelegramDialog {
  static constexpr std::size_t kMaxTitleBytes = 95U;
  static constexpr std::size_t kMaxSenderBytes = 63U;
  static constexpr std::size_t kMaxPreviewBytes = 159U;

  TelegramDialogId dialog_id{};
  DialogKind kind{DialogKind::DirectUser};
  foundation::StaticString<kMaxTitleBytes> title{};
  foundation::StaticString<kMaxSenderBytes> last_sender{};
  foundation::StaticString<kMaxPreviewBytes> last_message_preview{};
  system::UtcTimestamp last_message_utc{};
  std::int64_t top_message_id{0LL};
  std::int64_t read_inbox_max_id{0LL};
  std::uint32_t unread_count{0U};
  std::uint16_t unread_mention_count{0U};
  bool pinned{false};
  bool muted{false};
  bool has_queued_offline_reply{false};

  [[nodiscard]] constexpr bool is_broadcast_channel() const noexcept {
    return kind == DialogKind::Channel;
  }

  [[nodiscard]] constexpr bool has_unread() const noexcept { return unread_count > 0U; }

  [[nodiscard]] constexpr bool triggers_unread_alert() const noexcept {
    return (unread_count > 0U && !muted) || unread_mention_count > 0U;
  }
};

}  // namespace gbx::api::companion
