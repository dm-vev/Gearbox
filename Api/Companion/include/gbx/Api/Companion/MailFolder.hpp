/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   MailFolder.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for mail folder.
 * Primary types: MailFolderIdTag, MailFolderKind, MailFolder.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Companion/MailAccount.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::companion {

struct MailFolderIdTag {};
using MailFolderId = foundation::StrongId<MailFolderIdTag, std::uint32_t>;

enum class MailFolderKind : std::uint8_t {
  Inbox = 0,
  Drafts = 1,
  Outbox = 2,
  Sent = 3,
  Archive = 4,
  Trash = 5,
  Custom = 6,
};

[[nodiscard]] constexpr std::string_view canonical_mail_folder_label(
    MailFolderKind kind) noexcept {
  switch (kind) {
    case MailFolderKind::Inbox:
      return "Inbox";
    case MailFolderKind::Drafts:
      return "Drafts";
    case MailFolderKind::Outbox:
      return "Outbox";
    case MailFolderKind::Sent:
      return "Sent";
    case MailFolderKind::Archive:
      return "Archive";
    case MailFolderKind::Trash:
      return "Trash";
    case MailFolderKind::Custom:
      return "Custom";
  }
  return "Custom";
}

// Mailbox folder metadata tracking message counts and RFC 3501 / RFC 7162 CONDSTORE watermarks
// (`uid_validity` + `highest_modseq`) for fast incremental IMAP synchronization.
struct MailFolder {
  static constexpr std::size_t kMaxNameBytes = 63U;
  static constexpr std::size_t kMaxRemoteImapPathBytes = 95U;

  MailAccountId account_id{};
  MailFolderId folder_id{};
  MailFolderKind kind{MailFolderKind::Inbox};
  foundation::StaticString<kMaxNameBytes> title{};
  foundation::StaticString<kMaxRemoteImapPathBytes> remote_imap_mailbox{};
  std::uint32_t total_count{0U};
  std::uint32_t unread_count{0U};
  std::uint32_t uid_validity{0U};
  std::uint32_t uid_next{1U};
  std::uint64_t highest_modseq{0ULL};

  [[nodiscard]] std::string_view effective_title() const noexcept {
    return !title.empty() ? title.view() : canonical_mail_folder_label(kind);
  }

  [[nodiscard]] constexpr bool has_condstore_state() const noexcept {
    return uid_validity != 0U && highest_modseq != 0ULL;
  }
};

}  // namespace gbx::api::companion
