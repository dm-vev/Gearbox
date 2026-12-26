/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   TelegramClient.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for telegram client.
 * Primary types: TelegramUpdateKind, TelegramUpdateEvent, TelegramClient.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Companion/OfflineOutboxQueue.hpp"
#include "gbx/Api/Companion/OfflineOutboxRecord.hpp"
#include "gbx/Api/Companion/TelegramDialog.hpp"
#include "gbx/Api/Companion/TelegramFolder.hpp"
#include "gbx/Api/Companion/TelegramMediaPreview.hpp"
#include "gbx/Api/Companion/TelegramMessage.hpp"
#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/EventTopic.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"

namespace gbx::api::companion {

enum class TelegramUpdateKind : std::uint8_t {
  NewIncomingMessage = 0,
  MessageEdited = 1,
  OutboxMessageDelivered = 2,
  DialogReadStateChanged = 3,
  PreviewCachedOnSd = 4,
  SyncCycleCompleted = 5,
  MessageDeleted = 6,
};

struct TelegramUpdateEvent {
  TelegramUpdateKind kind{TelegramUpdateKind::NewIncomingMessage};
  TelegramDialogId dialog_id{};
  TelegramMessageId message_id{};
  std::uint32_t total_unread_dialogs{0U};
  foundation::MonotonicTime timestamp{};

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    if (const auto st = writer.write_u8(static_cast<std::uint8_t>(kind)); !st.is_ok()) return st;
    if (const auto st = writer.write_i64(dialog_id.raw()); !st.is_ok()) return st;
    if (const auto st = writer.write_i64(message_id.raw()); !st.is_ok()) return st;
    if (const auto st = writer.write_u32(total_unread_dialogs); !st.is_ok()) return st;
    return writer.write_monotonic_time(timestamp);
  }

  [[nodiscard]] static foundation::Expected<TelegramUpdateEvent> decode(
      ipc::MessageReader& reader) noexcept {
    const auto k = reader.read_u8();
    const auto dlg = reader.read_i64();
    const auto msg = reader.read_i64();
    const auto unr = reader.read_u32();
    const auto ts = reader.read_monotonic_time();
    if (!k.has_value()) return foundation::unexpected(k.error());
    if (!dlg.has_value()) return foundation::unexpected(dlg.error());
    if (!msg.has_value()) return foundation::unexpected(msg.error());
    if (!unr.has_value()) return foundation::unexpected(unr.error());
    if (!ts.has_value()) return foundation::unexpected(ts.error());

    TelegramUpdateEvent ev{};
    ev.kind = static_cast<TelegramUpdateKind>(k.value());
    ev.dialog_id = TelegramDialogId{dlg.value()};
    ev.message_id = TelegramMessageId{msg.value()};
    ev.total_unread_dialogs = unr.value();
    ev.timestamp = ts.value();
    return ev;
  }
};

inline constexpr std::string_view kTelegramUpdatesTopicName = "gbx.companion.telegram.updates";
inline constexpr auto kTelegramUpdatesTopic =
    ipc::TypedEventTopic<TelegramUpdateEvent, 1U, ipc::DeliveryQos::DropOldest,
                         ipc::RetainedStatePolicy::Volatile>::from_name(kTelegramUpdatesTopicName);

// Offline-first Telegram communicator client reading locally cached `/sd/sys/cache/telegram/`
// folders, dialogs, and messages at zero radio cost, queueing outbound replies, attachments,
// edits, and deletions into `/sd/sys/outbox/` while offline, and pulling incoming MTProto deltas
// + 320x240 RGB565 previews via `gearbox-bridge` during coalesced Wi-Fi bursts.
class TelegramClient {
 public:
  static constexpr std::string_view kServiceName = "gbx.companion.telegram";

  TelegramClient() noexcept = default;
  explicit TelegramClient(ipc::RpcClient rpc_connection) noexcept
      : rpc_(std::move(rpc_connection)) {}

  TelegramClient(const TelegramClient&) = delete;
  TelegramClient& operator=(const TelegramClient&) = delete;
  TelegramClient(TelegramClient&&) noexcept = default;
  TelegramClient& operator=(TelegramClient&&) noexcept = default;
  ~TelegramClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<TelegramClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<TelegramClient>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<TelegramClient>> async_connect(
      const ipc::ServiceDirectory& directory,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto ep = co_await directory.async_connect_service(
        kServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!ep.has_value()) {
      co_return foundation::unexpected(ep.error());
    }
    co_return TelegramClient{
        ipc::RpcClient{std::move(ep.value()), ipc::protocol_id_from_name(kServiceName)}};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  [[nodiscard]] foundation::Expected<std::size_t> list_folders(
      std::span<TelegramFolder> out_folders,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> list_dialogs(
      TelegramFolderId folder_id,
      std::span<TelegramDialog> out_dialogs,
      std::size_t offset = 0U,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Reads message history directly from the local microSD cache in reverse-chronological or
  // chronological window around `before_message_id` (`invalid()` = latest cached head).
  [[nodiscard]] foundation::Expected<std::size_t> get_messages(
      TelegramDialogId dialog_id,
      std::span<TelegramMessage> out_messages,
      TelegramMessageId before_message_id = TelegramMessageId::invalid(),
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Full-text UTF-8 (English + Russian Cyrillic) local SD search across cached chat logs.
  [[nodiscard]] foundation::Expected<std::size_t> search_local_messages(
      std::string_view utf8_query,
      std::span<TelegramMessage> out_matches,
      foundation::Optional<TelegramDialogId> dialog_filter = foundation::kNullOpt,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Persists an outgoing reply immediately into `/sd/sys/outbox/` + local dialog history so the
  // user can reply to chats completely offline; automatically flushes on the next Wi-Fi burst.
  [[nodiscard]] foundation::Expected<OfflineOutboxRecord> queue_send_text(
      TelegramDialogId dialog_id,
      std::string_view utf8_text,
      TelegramMessageId reply_to_message_id = TelegramMessageId::invalid(),
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<OfflineOutboxRecord>> async_queue_send_text(
      TelegramDialogId dialog_id,
      std::string_view utf8_text,
      TelegramMessageId reply_to_message_id = TelegramMessageId::invalid(),
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Stages an outgoing file, photo, or Opus `.ogg` voice note from `/sd` into `/sd/sys/outbox/`
  // for idempotent upload via `gearbox-bridge` on the next Wi-Fi burst.
  [[nodiscard]] foundation::Expected<OfflineOutboxRecord> queue_send_attachment(
      TelegramDialogId dialog_id,
      const storage::Path& attachment_sd_path,
      std::string_view caption_utf8 = "",
      TelegramMessageId reply_to_message_id = TelegramMessageId::invalid(),
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<OfflineOutboxRecord>>
  async_queue_send_attachment(
      TelegramDialogId dialog_id,
      storage::Path attachment_sd_path,
      std::string_view caption_utf8 = "",
      TelegramMessageId reply_to_message_id = TelegramMessageId::invalid(),
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Updates an existing outgoing message locally and queues an idempotent MTProto edit action
  // (or updates the unsent `PendingOnSd` draft in place if not yet transmitted).
  [[nodiscard]] foundation::Expected<OfflineOutboxRecord> queue_edit_message(
      TelegramDialogId dialog_id,
      TelegramMessageId message_id,
      std::string_view updated_utf8_text,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<OfflineOutboxRecord>>
  async_queue_edit_message(
      TelegramDialogId dialog_id,
      TelegramMessageId message_id,
      std::string_view updated_utf8_text,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Removes a message from the local dialog transcript and queues an idempotent MTProto deletion
  // (`revoke_for_everyone == true` revokes for both sides when permitted by Telegram).
  [[nodiscard]] foundation::Expected<OfflineOutboxRecord> queue_delete_message(
      TelegramDialogId dialog_id,
      TelegramMessageId message_id,
      bool revoke_for_everyone = true,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<OfflineOutboxRecord>>
  async_queue_delete_message(
      TelegramDialogId dialog_id,
      TelegramMessageId message_id,
      bool revoke_for_everyone = true,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status mark_read(
      TelegramDialogId dialog_id,
      TelegramMessageId max_read_message_id,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Triggers an immediate Wi-Fi burst synchronization cycle both flushing pending Telegram outbox
  // items AND pulling unseen incoming MTProto dialog/message deltas from `gearbox-bridge`
  // (returning the number of newly applied incoming deltas).
  [[nodiscard]] foundation::Expected<std::uint32_t> trigger_sync_now(
      foundation::Optional<TelegramDialogId> priority_dialog = foundation::kNullOpt,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::uint32_t>> async_trigger_sync_now(
      foundation::Optional<TelegramDialogId> priority_dialog = foundation::kNullOpt,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Requests a bridge-transcoded 320x240-fitted RGB565 / 4-bit dithered preview on `/sd`.
  [[nodiscard]] foundation::Expected<TelegramMediaPreview> request_media_preview(
      TelegramDialogId dialog_id,
      TelegramMessageId message_id,
      TranscodedPreviewFormat preferred_format = TranscodedPreviewFormat::Rgb565LittleEndian,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<TelegramMediaPreview>>
  async_request_media_preview(
      TelegramDialogId dialog_id,
      TelegramMessageId message_id,
      TranscodedPreviewFormat preferred_format = TranscodedPreviewFormat::Rgb565LittleEndian,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Downloads the full original attachment via `gearbox-bridge` into `destination_sd_directory`
  // (defaults to `/sd/downloads/`).
  [[nodiscard]] foundation::Expected<storage::Path> download_attachment_to_sd(
      TelegramDialogId dialog_id,
      TelegramMessageId message_id,
      const storage::Path& destination_sd_directory,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<storage::Path>>
  async_download_attachment_to_sd(
      TelegramDialogId dialog_id,
      TelegramMessageId message_id,
      storage::Path destination_sd_directory,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<ipc::TopicSubscription> subscribe_updates(
      const ipc::EventBusClient& event_bus, std::uint16_t queue_depth = 16U,
      bool receive_retained = false) const noexcept {
    return event_bus.subscribe_typed(kTelegramUpdatesTopic, queue_depth, receive_retained);
  }

 private:
  ipc::RpcClient rpc_{};
};

}  // namespace gbx::api::companion
