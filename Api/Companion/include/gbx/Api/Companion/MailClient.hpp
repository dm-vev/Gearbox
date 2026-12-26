/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   MailClient.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for mail client.
 * Primary types: MailUpdateKind, MailUpdateEvent, BilingualTextMatcher, MailClient.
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

#include "gbx/Api/Companion/MailAccount.hpp"
#include "gbx/Api/Companion/MailFolder.hpp"
#include "gbx/Api/Companion/MailMessage.hpp"
#include "gbx/Api/Companion/OfflineOutboxRecord.hpp"
#include "gbx/Api/Ipc/EventBusClient.hpp"
#include "gbx/Api/Ipc/EventTopic.hpp"
#include "gbx/Api/Ipc/RpcClient.hpp"
#include "gbx/Api/Ipc/ServiceDirectory.hpp"
#include "gbx/Api/Storage/File.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::api::companion {

enum class MailUpdateKind : std::uint8_t {
  NewMessagesArrived = 0,
  MessageFlagsChanged = 1,
  MessageMoved = 2,
  MessageDeleted = 3,
  OutboxMailSent = 4,
  AccountConfigurationChanged = 5,
  SyncCycleCompleted = 6,
};

struct MailUpdateEvent {
  MailUpdateKind kind{MailUpdateKind::NewMessagesArrived};
  MailAccountId account_id{};
  MailFolderId folder_id{};
  MailMessageUid message_uid{};
  std::uint32_t unread_in_folder{0U};
  foundation::MonotonicTime timestamp{};

  [[nodiscard]] foundation::Status encode(ipc::MessageWriter& writer) const noexcept {
    if (const auto st = writer.write_u8(static_cast<std::uint8_t>(kind)); !st.is_ok()) return st;
    if (const auto st = writer.write_u16(account_id.raw()); !st.is_ok()) return st;
    if (const auto st = writer.write_u32(folder_id.raw()); !st.is_ok()) return st;
    if (const auto st = writer.write_u64(message_uid.raw()); !st.is_ok()) return st;
    if (const auto st = writer.write_u32(unread_in_folder); !st.is_ok()) return st;
    return writer.write_monotonic_time(timestamp);
  }

  [[nodiscard]] static foundation::Expected<MailUpdateEvent> decode(
      ipc::MessageReader& reader) noexcept {
    const auto k = reader.read_u8();
    const auto acct = reader.read_u16();
    const auto fld = reader.read_u32();
    const auto uid = reader.read_u64();
    const auto unr = reader.read_u32();
    const auto ts = reader.read_monotonic_time();
    if (!k.has_value()) return foundation::unexpected(k.error());
    if (!acct.has_value()) return foundation::unexpected(acct.error());
    if (!fld.has_value()) return foundation::unexpected(fld.error());
    if (!uid.has_value()) return foundation::unexpected(uid.error());
    if (!unr.has_value()) return foundation::unexpected(unr.error());
    if (!ts.has_value()) return foundation::unexpected(ts.error());

    MailUpdateEvent ev{};
    ev.kind = static_cast<MailUpdateKind>(k.value());
    ev.account_id = MailAccountId{acct.value()};
    ev.folder_id = MailFolderId{fld.value()};
    ev.message_uid = MailMessageUid{uid.value()};
    ev.unread_in_folder = unr.value();
    ev.timestamp = ts.value();
    return ev;
  }
};

inline constexpr std::string_view kMailUpdatesTopicName = "gbx.companion.mail.updates";
inline constexpr auto kMailUpdatesTopic =
    ipc::TypedEventTopic<MailUpdateEvent, 1U, ipc::DeliveryQos::DropOldest,
                         ipc::RetainedStatePolicy::Volatile>::from_name(kMailUpdatesTopicName);

// Bilingual (ASCII Latin + Russian Cyrillic U+0410..U+044F / U+0401 / U+0451) case-folding helper
// used for instant offline full-text filtering across cached email subjects, senders, and SD bodies.
class BilingualTextMatcher {
 public:
  BilingualTextMatcher() = delete;

  [[nodiscard]] static constexpr char32_t fold_en_ru_codepoint(char32_t cp) noexcept {
    if (cp >= U'A' && cp <= U'Z') {
      return cp + (U'a' - U'A');
    }
    if (cp >= 0x0410U && cp <= 0x042FU) {  // Cyrillic 'А'..'Я' -> 'а'..'я'
      return cp + 0x20U;
    }
    if (cp == 0x0401U) {  // Cyrillic 'Ё' -> 'ё'
      return 0x0451U;
    }
    return cp;
  }

  [[nodiscard]] static constexpr bool contains_case_insensitive_utf8(
      std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty()) {
      return true;
    }
    if (haystack.empty()) {
      return false;
    }
    std::size_t h_pos = 0U;
    while (h_pos < haystack.size()) {
      std::size_t h_cur = h_pos;
      std::size_t n_cur = 0U;
      bool matched = true;
      while (n_cur < needle.size()) {
        if (h_cur >= haystack.size()) {
          matched = false;
          break;
        }
        const auto h_cp = foundation::utf8::decode_one(haystack.substr(h_cur));
        const auto n_cp = foundation::utf8::decode_one(needle.substr(n_cur));
        if (!h_cp.valid || !n_cp.valid || h_cp.byte_length == 0U || n_cp.byte_length == 0U) {
          matched = false;
          break;
        }
        if (fold_en_ru_codepoint(h_cp.codepoint) != fold_en_ru_codepoint(n_cp.codepoint)) {
          matched = false;
          break;
        }
        h_cur += h_cp.byte_length;
        n_cur += n_cp.byte_length;
      }
      if (matched) {
        return true;
      }
      const auto step = foundation::utf8::decode_one(haystack.substr(h_pos));
      h_pos += (step.byte_length > 0U) ? step.byte_length : 1U;
    }
    return false;
  }
};

// BlackBerry Bold 9900-grade multi-account offline-first email client supporting cached SD bodies,
// bilingual EN/RU full-text SD search, draft editing, Archive/Trash folder moves, offline outbox
// queuing, EventBus update subscriptions, and attachment downloads.
class MailClient {
 public:
  static constexpr std::string_view kServiceName = "gbx.companion.mail";

  MailClient() noexcept = default;
  explicit MailClient(ipc::RpcClient rpc_connection) noexcept
      : rpc_(std::move(rpc_connection)) {}

  MailClient(const MailClient&) = delete;
  MailClient& operator=(const MailClient&) = delete;
  MailClient(MailClient&&) noexcept = default;
  MailClient& operator=(MailClient&&) noexcept = default;
  ~MailClient() noexcept = default;

  [[nodiscard]] static foundation::Expected<MailClient> connect(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<MailClient>> async_connect(
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<MailClient>> async_connect(
      const ipc::ServiceDirectory& directory,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto ep = co_await directory.async_connect_service(
        kServiceName, ipc::ServiceVersion{1U, 0U}, deadline, executor);
    if (!ep.has_value()) {
      co_return foundation::unexpected(ep.error());
    }
    co_return MailClient{
        ipc::RpcClient{std::move(ep.value()), ipc::protocol_id_from_name(kServiceName)}};
  }

  [[nodiscard]] bool is_connected() const noexcept { return rpc_.is_connected(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_connected(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return rpc_.handle(); }

  [[nodiscard]] foundation::Expected<std::size_t> list_accounts(
      std::span<MailAccount> out_accounts,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status upsert_account(
      const MailAccount& account_config,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status delete_account(
      MailAccountId account_id,
      bool purge_cached_sd_messages = true,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_delete_account(
      MailAccountId account_id,
      bool purge_cached_sd_messages = true,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> list_folders(
      MailAccountId account_id,
      std::span<MailFolder> out_folders,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<std::size_t> list_headers(
      MailAccountId account_id,
      MailFolderId folder_id,
      std::span<MailMessage> out_headers,
      std::size_t offset = 0U,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Opens a zero-heap read-only `storage::File` handle directly over the clean plain-text / Markdown
  // converted email body cached on `/sd`.
  [[nodiscard]] foundation::Expected<storage::File> read_body_stream(
      const MailMessage& message) const noexcept {
    if (message.body_sd_path.empty()) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
    }
    return storage::File::open(message.body_sd_path, storage::OpenOptions::read_only());
  }

  // Searches cached subjects, correspondents, and SD-stored plain-text bodies in English and Russian.
  [[nodiscard]] foundation::Expected<std::size_t> search_full_text_on_sd(
      std::string_view utf8_query,
      std::span<MailMessage> out_matches,
      foundation::Optional<MailAccountId> account_filter = foundation::kNullOpt,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<MailMessageUid> save_draft(
      const MailComposeDraft& draft,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Persists an outgoing message into `/sd/sys/outbox/` so emails composed offline in the field
  // transmit automatically via `gearbox-bridge` or direct SMTP-TLS on the next Wi-Fi burst.
  [[nodiscard]] foundation::Expected<OfflineOutboxRecord> queue_send_mail(
      const MailComposeDraft& draft,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<OfflineOutboxRecord>> async_queue_send_mail(
      MailComposeDraft draft,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status update_message_flags(
      MailAccountId account_id, MailFolderId folder_id, MailMessageUid message_uid,
      MailMessageFlags flags_to_set, MailMessageFlags flags_to_clear = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Moves `message_uid` between folders (e.g. `Inbox` -> `Archive` or `Inbox` -> `Trash`) in the
  // local microSD cache and stages the corresponding IMAP `MOVE` / `COPY`+`EXPUNGE` operation.
  [[nodiscard]] foundation::Expected<MailMessageUid> move_message(
      MailAccountId account_id,
      MailFolderId source_folder_id,
      MailMessageUid message_uid,
      MailFolderId destination_folder_id,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<MailMessageUid>> async_move_message(
      MailAccountId account_id,
      MailFolderId source_folder_id,
      MailMessageUid message_uid,
      MailFolderId destination_folder_id,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Convenience helper resolving a canonical destination folder (`MailFolderKind::Archive` or
  // `MailFolderKind::Trash`) on `account_id` and moving `message_uid` into it.
  [[nodiscard]] foundation::Expected<MailMessageUid> move_message_to_folder_kind(
      MailAccountId account_id,
      MailFolderId source_folder_id,
      MailMessageUid message_uid,
      MailFolderKind destination_kind,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  // Moves `message_uid` to `MailFolderKind::Trash` when `permanent_expunge == false`, or
  // permanently expunges the message from both `/sd` cache and remote IMAP mailbox when `true`.
  [[nodiscard]] foundation::Status delete_message(
      MailAccountId account_id,
      MailFolderId folder_id,
      MailMessageUid message_uid,
      bool permanent_expunge = false,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_delete_message(
      MailAccountId account_id,
      MailFolderId folder_id,
      MailMessageUid message_uid,
      bool permanent_expunge = false,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<storage::Path> download_attachment(
      MailAccountId account_id, MailFolderId folder_id, MailMessageUid message_uid,
      std::uint16_t attachment_index, const storage::Path& destination_sd_directory,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<storage::Path>> async_download_attachment(
      MailAccountId account_id, MailFolderId folder_id, MailMessageUid message_uid,
      std::uint16_t attachment_index, storage::Path destination_sd_directory,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status trigger_sync_now(
      foundation::Optional<MailAccountId> single_account = foundation::kNullOpt,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_trigger_sync_now(
      foundation::Optional<MailAccountId> single_account = foundation::kNullOpt,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Expected<ipc::TopicSubscription> subscribe_updates(
      const ipc::EventBusClient& event_bus, std::uint16_t queue_depth = 16U,
      bool receive_retained = false) const noexcept {
    return event_bus.subscribe_typed(kMailUpdatesTopic, queue_depth, receive_retained);
  }

 private:
  ipc::RpcClient rpc_{};
};

static_assert(BilingualTextMatcher::contains_case_insensitive_utf8(
    "Отчёт по экспедиции Gearbox6", "ЭКСПЕДИЦИИ"));
static_assert(BilingualTextMatcher::contains_case_insensitive_utf8(
    "Gearbox6 Field Dispatch", "dispatch"));

}  // namespace gbx::api::companion
