/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   TelegramMessage.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for telegram message.
 * Primary types: TelegramMessageIdTag, TelegramDeliveryStatus, TelegramMessage.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Companion/OfflineOutboxRecord.hpp"
#include "gbx/Api/Companion/TelegramDialog.hpp"
#include "gbx/Api/Companion/TelegramMediaPreview.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::companion {

struct TelegramMessageIdTag {};
using TelegramMessageId = foundation::StrongId<TelegramMessageIdTag, std::int64_t>;

enum class TelegramDeliveryStatus : std::uint8_t {
  QueuedInOfflineOutbox = 0,
  UploadingToBridge = 1,
  DeliveredToTelegram = 2,
  ReadByPeer = 3,
  FailedPermanent = 4,
};

// Single UTF-8 (Latin + Cyrillic) Telegram chat message record stored in the local microSD
// dialog log with optional 320x240 bridge-transcoded photo/document preview descriptor.
struct TelegramMessage {
  static constexpr std::size_t kMaxSenderNameBytes = 63U;
  static constexpr std::size_t kMaxTextBytes = 1023U;

  TelegramDialogId dialog_id{};
  TelegramMessageId message_id{};
  foundation::StaticString<kMaxSenderNameBytes> sender_name{};
  system::UtcTimestamp sent_utc{};
  bool edited{false};
  bool outgoing{false};
  TelegramDeliveryStatus delivery_status{TelegramDeliveryStatus::DeliveredToTelegram};
  TelegramMessageId reply_to_message_id{};
  foundation::StaticString<kMaxTextBytes> text{};
  foundation::Optional<TelegramMediaPreview> media_preview{foundation::kNullOpt};
  foundation::Optional<OutboxItemId> pending_outbox_id{foundation::kNullOpt};

  [[nodiscard]] constexpr bool is_reply() const noexcept {
    return reply_to_message_id.is_valid();
  }

  [[nodiscard]] constexpr bool has_attachment() const noexcept {
    return media_preview.has_value() && media_preview.value().file_id != 0ULL;
  }

  [[nodiscard]] constexpr bool is_pending_offline_sync() const noexcept {
    return outgoing && (delivery_status == TelegramDeliveryStatus::QueuedInOfflineOutbox ||
                        delivery_status == TelegramDeliveryStatus::UploadingToBridge);
  }
};

}  // namespace gbx::api::companion
