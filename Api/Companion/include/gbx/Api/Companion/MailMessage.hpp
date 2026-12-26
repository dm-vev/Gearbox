/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   MailMessage.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for mail message.
 * Primary types: MailMessageUidTag, MailFlagBit, MailAttachmentInfo, MailMessage.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Companion/MailAccount.hpp"
#include "gbx/Api/Companion/MailFolder.hpp"
#include "gbx/Api/Storage/Path.hpp"
#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::companion {

struct MailMessageUidTag {};
using MailMessageUid = foundation::StrongId<MailMessageUidTag, std::uint64_t>;

enum class MailFlagBit : std::uint32_t {
  None = 0U,
  Seen = (1U << 0),
  Flagged = (1U << 1),
  Answered = (1U << 2),
  Draft = (1U << 3),
  HasAttachments = (1U << 4),
  BodyStoredOnSd = (1U << 5),
  HtmlConvertedToText = (1U << 6),
};

using MailMessageFlags = foundation::Flags<MailFlagBit>;

[[nodiscard]] constexpr MailMessageFlags operator|(MailFlagBit lhs, MailFlagBit rhs) noexcept {
  return MailMessageFlags{lhs} | MailFlagBit{rhs};
}

struct MailAttachmentInfo {
  static constexpr std::size_t kMaxFileNameBytes = 79U;
  static constexpr std::size_t kMaxMimeBytes = 47U;

  std::uint16_t attachment_index{0U};
  foundation::StaticString<kMaxFileNameBytes> file_name{};
  foundation::StaticString<kMaxMimeBytes> mime_type{};
  std::uint64_t size_bytes{0ULL};
  bool cached_on_sd{false};
  storage::Path local_sd_path{};
};

// Email envelope header paired with a microSD path (`body_sd_path`) holding the UTF-8
// plain-text or HTML-to-Markdown converted message body and bounded attachment descriptors.
struct MailMessage {
  static constexpr std::size_t kMaxSubjectBytes = 127U;
  static constexpr std::size_t kMaxAddressListBytes = 127U;
  static constexpr std::size_t kMaxSnippetBytes = 127U;
  static constexpr std::size_t kMaxAttachments = 8U;

  MailAccountId account_id{};
  MailFolderId folder_id{};
  MailMessageUid message_uid{};
  foundation::StaticString<kMaxSubjectBytes> subject{};
  foundation::StaticString<kMaxAddressListBytes> from{};
  foundation::StaticString<kMaxAddressListBytes> to{};
  foundation::StaticString<kMaxAddressListBytes> cc{};
  foundation::StaticString<kMaxAddressListBytes> bcc{};
  foundation::StaticString<kMaxSnippetBytes> preview_snippet{};
  system::UtcTimestamp date_utc{};
  MailMessageFlags flags{};
  std::uint16_t attachment_count{0U};
  std::array<MailAttachmentInfo, kMaxAttachments> attachment_list{};
  storage::Path body_sd_path{};

  [[nodiscard]] constexpr bool is_seen() const noexcept { return flags.has(MailFlagBit::Seen); }
  [[nodiscard]] constexpr bool is_flagged() const noexcept {
    return flags.has(MailFlagBit::Flagged);
  }
  [[nodiscard]] constexpr bool is_answered() const noexcept {
    return flags.has(MailFlagBit::Answered);
  }
  [[nodiscard]] constexpr bool has_attachments() const noexcept {
    return attachment_count > 0U || flags.has(MailFlagBit::HasAttachments);
  }

  [[nodiscard]] std::span<const MailAttachmentInfo> attachments() const noexcept {
    const std::size_t n =
        (attachment_count <= kMaxAttachments) ? attachment_count : kMaxAttachments;
    return std::span<const MailAttachmentInfo>{attachment_list.data(), n};
  }

  [[nodiscard]] foundation::Status add_attachment(const MailAttachmentInfo& info) noexcept {
    if (attachment_count >= kMaxAttachments) {
      return foundation::StatusCode::BufferTooSmall;
    }
    attachment_list[attachment_count++] = info;
    flags.set(MailFlagBit::HasAttachments);
    return foundation::Status::ok();
  }
};

// Outgoing email draft or offline composition payload submitted to `MailClient`.
struct MailComposeDraft {
  static constexpr std::size_t kMaxInlineBodyBytes = 2047U;
  static constexpr std::size_t kMaxAttachedFiles = 4U;

  MailAccountId account_id{};
  MailMessageUid existing_draft_uid{};
  MailMessageUid in_reply_to_uid{};
  foundation::StaticString<MailMessage::kMaxAddressListBytes> to{};
  foundation::StaticString<MailMessage::kMaxAddressListBytes> cc{};
  foundation::StaticString<MailMessage::kMaxAddressListBytes> bcc{};
  foundation::StaticString<MailMessage::kMaxSubjectBytes> subject{};
  foundation::StaticString<kMaxInlineBodyBytes> body_utf8{};
  storage::Path large_body_sd_path{};
  std::uint8_t attachment_file_count{0U};
  std::array<storage::Path, kMaxAttachedFiles> attachment_sd_paths{};

  [[nodiscard]] bool has_any_recipient() const noexcept {
    return !to.empty() || !cc.empty() || !bcc.empty();
  }

  [[nodiscard]] std::span<const storage::Path> attached_sd_files() const noexcept {
    const std::size_t n =
        (attachment_file_count <= kMaxAttachedFiles) ? attachment_file_count : kMaxAttachedFiles;
    return std::span<const storage::Path>{attachment_sd_paths.data(), n};
  }

  [[nodiscard]] foundation::Status attach_sd_file(const storage::Path& sd_file_path) noexcept {
    if (sd_file_path.empty()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (attachment_file_count >= kMaxAttachedFiles) {
      return foundation::StatusCode::BufferTooSmall;
    }
    attachment_sd_paths[attachment_file_count++] = sd_file_path;
    return foundation::Status::ok();
  }

  [[nodiscard]] foundation::Status validate_for_send() const noexcept {
    if (!account_id.is_valid() || !has_any_recipient()) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (attachment_file_count > kMaxAttachedFiles) {
      return foundation::StatusCode::OutOfRange;
    }
    return foundation::Status::ok();
  }
};

}  // namespace gbx::api::companion
