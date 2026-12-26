/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   MailAccount.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for mail account.
 * Primary types: MailAccountIdTag, SyncTransport, MailTlsMode, MailServerEndpoint.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Api/Companion/BridgeEndpointConfig.hpp"
#include "gbx/Api/Security/KeyStoreClient.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/StrongId.hpp"

namespace gbx::api::companion {

struct MailAccountIdTag {};
using MailAccountId = foundation::StrongId<MailAccountIdTag, std::uint16_t>;

enum class SyncTransport : std::uint8_t {
  ViaCompanionBridge = 0,
  DirectImapSmtpTls = 1,
};

enum class MailTlsMode : std::uint8_t {
  ImplicitTls = 0,
  StartTlsRequired = 1,
};

struct MailServerEndpoint {
  static constexpr std::size_t kMaxHostBytes = 95U;

  foundation::StaticString<kMaxHostBytes> host{};
  std::uint16_t port{993U};
  MailTlsMode tls_mode{MailTlsMode::ImplicitTls};

  [[nodiscard]] bool is_configured() const noexcept { return !host.empty() && port != 0U; }
};

// Multi-account email configuration supporting both low-overhead sync via `gearbox-bridge`
// and autonomous direct ESP32-S3 Wi-Fi IMAP4rev1 + SMTP over TLS (`PRODUCT_VISION.md` §3.3 & §6.1).
struct MailAccount {
  static constexpr std::size_t kMaxDisplayNameBytes = 63U;
  static constexpr std::size_t kMaxEmailBytes = 95U;
  static constexpr std::size_t kMaxSignatureBytes = 127U;

  MailAccountId account_id{};
  foundation::StaticString<kMaxDisplayNameBytes> display_name{};
  foundation::StaticString<kMaxEmailBytes> email_address{};
  foundation::StaticString<kMaxSignatureBytes> signature_utf8{};
  SyncTransport sync_transport{SyncTransport::ViaCompanionBridge};
  MailServerEndpoint imap_endpoint{};
  MailServerEndpoint smtp_endpoint{};
  security::KeySlotId credential_key_slot{};
  std::uint16_t sync_window_days{30U};
  std::uint32_t max_inline_body_prefetch_bytes{32'768U};
  bool enabled{true};

  [[nodiscard]] static MailAccount make_direct_imap_smtp(
      MailAccountId id, std::string_view sender_name, std::string_view address,
      std::string_view imap_host, std::string_view smtp_host,
      security::KeySlotId secret_slot) noexcept {
    MailAccount acct{};
    acct.account_id = id;
    (void)acct.display_name.assign(sender_name);
    (void)acct.email_address.assign(address);
    acct.sync_transport = SyncTransport::DirectImapSmtpTls;
    (void)acct.imap_endpoint.host.assign(imap_host);
    acct.imap_endpoint.port = 993U;
    acct.imap_endpoint.tls_mode = MailTlsMode::ImplicitTls;
    (void)acct.smtp_endpoint.host.assign(smtp_host);
    acct.smtp_endpoint.port = 465U;
    acct.smtp_endpoint.tls_mode = MailTlsMode::ImplicitTls;
    acct.credential_key_slot = secret_slot;
    return acct;
  }

  [[nodiscard]] foundation::Status validate() const noexcept {
    if (!account_id.is_valid() || email_address.empty() ||
        email_address.find("@") == std::string_view::npos) {
      return foundation::StatusCode::InvalidArgument;
    }
    if (sync_window_days == 0U || sync_window_days > 3650U) {
      return foundation::StatusCode::OutOfRange;
    }
    if (sync_transport == SyncTransport::DirectImapSmtpTls) {
      if (!imap_endpoint.is_configured() || !smtp_endpoint.is_configured()) {
        return foundation::StatusCode::InvalidArgument;
      }
      if (!credential_key_slot.is_valid()) {
        return foundation::StatusCode::KeyNotFound;
      }
    }
    return foundation::Status::ok();
  }
};

}  // namespace gbx::api::companion
