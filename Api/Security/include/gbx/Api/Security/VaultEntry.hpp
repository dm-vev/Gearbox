/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiSecurity
 * File:   VaultEntry.hpp
 *
 * Layer 2 cryptographic primitives, vault, TOTP, and keystore API header for vault entry.
 * Primary types: VaultEntryIdTag, EntryCategory, SecretFieldKind, VaultEntry.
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

#include "gbx/Api/System/Clock.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"
#include "gbx/Foundation/Utf8.hpp"
#include "gbx/Foundation/Uuid.hpp"

namespace gbx::api::security {

struct VaultEntryIdTag {};
using VaultEntryId = foundation::StrongId<VaultEntryIdTag, std::uint64_t>;

// High-level secret classification in the Gearbox6 encrypted Password & Secret Manager.
enum class EntryCategory : std::uint8_t {
  LoginPassword = 0,
  SshKey = 1,
  ApiToken = 2,
  SecureNote = 3,
  WifiPassword = 4,
  SeedPhrase = 5,
};

// Individual encrypted secret payload slots attached to a `VaultEntry` inside the Vault container.
// Secret slots are NEVER materialized in `VaultEntry` list/search results; they are decrypted
// strictly on demand into caller-sized spans or `SecureBuffer<N>` (up to `kMaxSecretPayloadBytes`,
// 4096 bytes) via `VaultSession::read_entry_secret(...)`.
enum class SecretFieldKind : std::uint8_t {
  PrimarySecret = 0,      // Login password, API token, Wi-Fi PSK, or BIP-39 mnemonic phrase
  TotpUriOrSeed = 1,      // `otpauth://...` URI or Base32 shared TOTP secret
  PrivateKeyPayload = 2,  // Encrypted PEM/OpenSSH private key or token key material
  ProtectedNotes = 3,     // Recovery codes or confidential free-form UTF-8 notes
};

namespace detail {

[[nodiscard]] constexpr bool is_well_formed_utf8(std::string_view text) noexcept {
  std::size_t offset = 0U;
  while (offset < text.size()) {
    const auto decoded = foundation::utf8::decode_one(text.substr(offset));
    if (!decoded.valid || decoded.byte_length == 0U) {
      return false;
    }
    offset += decoded.byte_length;
  }
  return true;
}

}  // namespace detail

// Copyable, zero-heap metadata record describing a single Vault secret item (Latin + Cyrillic UTF-8
// safe). Contains ZERO plaintext password/token/seed bytes so instant QWERTY incremental search in
// the Vault UI never decrypts secret fields into list models.
struct VaultEntry {
  static constexpr std::size_t kMaxTitleBytes = 63U;
  static constexpr std::size_t kMaxUsernameBytes = 63U;
  static constexpr std::size_t kMaxUrlBytes = 127U;
  static constexpr std::size_t kMaxTagBytes = 23U;
  static constexpr std::size_t kMaxTagsPerEntry = 4U;
  static constexpr std::size_t kMaxSecretPayloadBytes = 4'096U;

  using TagString = foundation::StaticString<kMaxTagBytes>;

  VaultEntryId entry_id{};
  foundation::Uuid128 keepass_uuid{};  // Preserves lossless 128-bit UUID across `.kdbx` sync
  EntryCategory category{EntryCategory::LoginPassword};
  bool favorite{false};
  bool totp_config_present{false};
  bool private_key_present{false};
  bool protected_notes_present{false};
  std::uint8_t tag_count{0U};
  foundation::StaticString<kMaxTitleBytes> title{};
  foundation::StaticString<kMaxUsernameBytes> username{};
  foundation::StaticString<kMaxUrlBytes> url{};
  std::array<TagString, kMaxTagsPerEntry> tags{};
  system::UtcTimestamp created_utc{};
  system::UtcTimestamp modified_utc{};

  [[nodiscard]] std::span<const TagString> active_tags() const noexcept {
    const std::size_t bounded =
        (tag_count <= kMaxTagsPerEntry) ? static_cast<std::size_t>(tag_count) : kMaxTagsPerEntry;
    return std::span<const TagString>{tags.data(), bounded};
  }

  [[nodiscard]] foundation::Status add_tag(std::string_view tag_utf8) noexcept {
    if (tag_utf8.empty() || !detail::is_well_formed_utf8(tag_utf8)) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (tag_utf8.size() > kMaxTagBytes) {
      return foundation::StatusCode::BufferTooSmall;
    }
    for (const auto& existing : active_tags()) {
      if (existing.view() == tag_utf8) {
        return foundation::Status::ok();
      }
    }
    if (tag_count >= kMaxTagsPerEntry) {
      return foundation::StatusCode::OutOfRange;
    }
    if (!tags[tag_count].assign(tag_utf8)) {
      return foundation::StatusCode::BufferTooSmall;
    }
    ++tag_count;
    return foundation::Status::ok();
  }

  void clear_tags() noexcept {
    for (auto& tag_slot : tags) {
      tag_slot.clear();
    }
    tag_count = 0U;
  }

  [[nodiscard]] bool has_tag(std::string_view needle) const noexcept {
    for (const auto& tag_item : active_tags()) {
      if (tag_item.view() == needle) {
        return true;
      }
    }
    return false;
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (title.empty() || !detail::is_well_formed_utf8(title.view())) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (!detail::is_well_formed_utf8(username.view()) ||
        !detail::is_well_formed_utf8(url.view())) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (tag_count > kMaxTagsPerEntry) {
      return foundation::StatusCode::OutOfRange;
    }
    for (const auto& tag_item : active_tags()) {
      if (tag_item.empty() || !detail::is_well_formed_utf8(tag_item.view())) {
        return foundation::StatusCode::InvalidArgument;
      }
    }
    return foundation::Status::ok();
  }
};

// Fluent builder constructing validated `VaultEntry` metadata records.
class VaultEntryBuilder {
 public:
  VaultEntryBuilder() noexcept = default;

  VaultEntryBuilder& id(VaultEntryId existing_id) noexcept {
    entry_.entry_id = existing_id;
    return *this;
  }

  VaultEntryBuilder& uuid(const foundation::Uuid128& kdbx_uuid) noexcept {
    entry_.keepass_uuid = kdbx_uuid;
    return *this;
  }

  VaultEntryBuilder& category(EntryCategory entry_category) noexcept {
    entry_.category = entry_category;
    return *this;
  }

  VaultEntryBuilder& title(std::string_view entry_title) noexcept {
    if (!entry_.title.assign(entry_title) || entry_.title.size() != entry_title.size()) {
      sticky_error_ = foundation::StatusCode::BufferTooSmall;
    }
    return *this;
  }

  VaultEntryBuilder& username(std::string_view login_name) noexcept {
    if (!entry_.username.assign(login_name) || entry_.username.size() != login_name.size()) {
      sticky_error_ = foundation::StatusCode::BufferTooSmall;
    }
    return *this;
  }

  VaultEntryBuilder& url(std::string_view service_url) noexcept {
    if (!entry_.url.assign(service_url) || entry_.url.size() != service_url.size()) {
      sticky_error_ = foundation::StatusCode::BufferTooSmall;
    }
    return *this;
  }

  VaultEntryBuilder& add_tag(std::string_view tag_text) noexcept {
    const foundation::Status st = entry_.add_tag(tag_text);
    if (!st.is_ok()) {
      sticky_error_ = st;
    }
    return *this;
  }

  VaultEntryBuilder& favorite(bool is_fav = true) noexcept {
    entry_.favorite = is_fav;
    return *this;
  }

  VaultEntryBuilder& has_totp(bool present = true) noexcept {
    entry_.totp_config_present = present;
    return *this;
  }

  VaultEntryBuilder& has_private_key(bool present = true) noexcept {
    entry_.private_key_present = present;
    return *this;
  }

  VaultEntryBuilder& has_protected_notes(bool present = true) noexcept {
    entry_.protected_notes_present = present;
    return *this;
  }

  VaultEntryBuilder& timestamps(const system::UtcTimestamp& created,
                                const system::UtcTimestamp& modified) noexcept {
    entry_.created_utc = created;
    entry_.modified_utc = modified;
    return *this;
  }

  [[nodiscard]] foundation::Expected<VaultEntry> build() const noexcept {
    if (!sticky_error_.is_ok()) {
      return foundation::unexpected(sticky_error_);
    }
    const foundation::Status valid_st = entry_.validate();
    if (!valid_st.is_ok()) {
      return foundation::unexpected(valid_st);
    }
    return entry_;
  }

 private:
  VaultEntry entry_{};
  foundation::Status sticky_error_{foundation::Status::ok()};
};

[[nodiscard]] constexpr std::string_view entry_category_name(EntryCategory category) noexcept {
  switch (category) {
    case EntryCategory::LoginPassword: return "LoginPassword";
    case EntryCategory::SshKey: return "SshKey";
    case EntryCategory::ApiToken: return "ApiToken";
    case EntryCategory::SecureNote: return "SecureNote";
    case EntryCategory::WifiPassword: return "WifiPassword";
    case EntryCategory::SeedPhrase: return "SeedPhrase";
  }
  return "Unknown";
}

}  // namespace gbx::api::security
