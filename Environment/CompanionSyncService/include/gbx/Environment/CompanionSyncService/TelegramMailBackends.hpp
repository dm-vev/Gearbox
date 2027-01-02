/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   TelegramMailBackends.hpp
 *
 * CompanionSyncService backends for Telegram dialogs/media and multi-account IMAP/SMTP mail.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/Companion/BridgeFrameCodec.hpp"
#include "gbx/Environment/CompanionSyncService/OfflineOutboxStore.hpp"
#include "gbx/Environment/CompanionSyncService/OutboxDiskPersistence.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::companion_sync_service
{

struct TelegramMediaMeta
{
    std::uint16_t width{0U};
    std::uint16_t height{0U};
    std::uint32_t byteLen{0U};
    foundation::StaticString<64U> sha256Hex{};
    foundation::StaticString<64U> sdAttachmentPath{};
};

// CompanionBridge CBOR command builder/parser for Telegram (dialogs, send, 320x240 image fetch,
// SD attachment staging, and offline outbox queueing) matching gearbox_bridge.py.
class TelegramSyncBackend
{
public:
    static constexpr std::string_view kMediaDir = "/sd/telegram/media/";

    [[nodiscard]] static foundation::Expected<std::size_t>
    BuildListDialogsFrame(std::uint32_t seqId, bool filterFolder, std::uint32_t folderId,
                          std::span<std::uint8_t> outFrame) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    BuildSendMessageFrame(std::uint32_t seqId, std::uint64_t dialogId, std::string_view text,
                          std::string_view clientMsgId, std::span<std::uint8_t> outFrame) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    BuildMediaPreviewFrame(std::uint32_t seqId, std::uint64_t dialogId, std::uint64_t messageId,
                           std::span<std::uint8_t> outFrame) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    BuildPullDigestsFrame(std::uint32_t seqId, std::uint64_t sinceMessageId, std::uint16_t limit,
                          std::span<std::uint8_t> outFrame,
                          std::uint64_t after = UINT64_MAX) noexcept;

    [[nodiscard]] static foundation::Expected<TelegramMediaMeta>
    ParseMediaPreviewAck(std::span<const std::uint8_t> ackCborPayload, std::uint64_t dialogId,
                         std::uint64_t messageId) noexcept;

    // Enqueues a Telegram send as a CBOR control payload into OfflineOutboxStore for burst flush.
    [[nodiscard]] static foundation::Expected<std::uint64_t>
    QueueOfflineSend(OfflineOutboxStore& outbox, std::uint64_t dialogId, std::string_view text,
                     std::string_view clientMsgId, std::uint64_t nowMs,
                     std::uint64_t reply = 0) noexcept;
};

struct MailAccountConfig
{
    std::uint32_t accountId{0U};
    foundation::StaticString<64U> address{};
    foundation::StaticString<64U> imapHost{};
    std::uint16_t imapPort{993U};
    foundation::StaticString<64U> smtpHost{};
    std::uint16_t smtpPort{465U};
    bool useCompanionBridge{true};
    bool active{false};
};

// Multi-account Mail sync backend supporting IMAP/SMTP command formatting, bridge relay,
// zero-heap HTML-to-plain-text sanitization, and offline /sd/outbox/ queueing.
class MailSyncBackend
{
public:
    static constexpr std::size_t kMaxAccounts = 4U;

    [[nodiscard]] foundation::Status AddAccount(const MailAccountConfig& account) noexcept;
    [[nodiscard]] const MailAccountConfig* FindAccount(std::uint32_t accountId) const noexcept;
    [[nodiscard]] std::size_t AccountCount() const noexcept { return m_accountCount; }

    [[nodiscard]] static foundation::Expected<std::size_t>
    FormatImapFetchCommand(std::uint32_t tagNum, std::uint32_t startUid, std::uint32_t endUid,
                           std::span<char> outCommand) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    FormatSmtpEnvelope(std::string_view fromAddr, std::string_view toAddr, std::string_view subject,
                       std::string_view bodyText, std::span<char> outSmtpScript) noexcept;

    // Strips HTML tags, <script>/<style> blocks, and decodes common HTML entities into plain text.
    [[nodiscard]] static foundation::Expected<std::size_t>
    HtmlToPlainText(std::string_view html, std::span<char> outPlainText) noexcept;

    [[nodiscard]] static foundation::Expected<std::uint64_t>
    QueueOfflineDraft(OfflineOutboxStore& outbox, std::uint32_t accountId, std::string_view toAddr,
                      std::string_view subject, std::string_view snippet, std::uint64_t nowMs,
                      std::string_view clientId = {}) noexcept;

private:
    std::array<MailAccountConfig, kMaxAccounts> m_accounts{};
    std::size_t m_accountCount{0U};
};

} // namespace gbx::environment::companion_sync_service
