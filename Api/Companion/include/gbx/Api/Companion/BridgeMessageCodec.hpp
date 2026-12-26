/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   BridgeMessageCodec.hpp
 *
 * Bounds-checked little-endian payload codecs for companion bridge digests,
 * streaming AI chunks, and encrypted backup chunks. All structs use fixed
 * StaticString storage or borrowed spans with zero heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::companion
{

/// @brief Compact Telegram message summary pushed by the companion bridge.
struct TelegramDigestMessage
{
    static constexpr std::size_t kMaxSenderBytes = 63U;
    static constexpr std::size_t kMaxPreviewBytes = 255U;
    static constexpr std::uint8_t kFlagOutgoing = 1U << 0U;
    static constexpr std::uint8_t kFlagEdited = 1U << 1U;

    std::uint64_t dialogId{0ULL};
    std::uint64_t messageId{0ULL};
    std::uint64_t timestampUtcSec{0ULL};
    std::uint8_t flags{0U};
    foundation::StaticString<kMaxSenderBytes> sender{};
    foundation::StaticString<kMaxPreviewBytes> preview{};
};

/// @brief Compact email header and snippet pushed by the companion bridge.
struct MailDigestMessage
{
    static constexpr std::size_t kMaxSenderBytes = 95U;
    static constexpr std::size_t kMaxSubjectBytes = 127U;
    static constexpr std::size_t kMaxSnippetBytes = 191U;
    static constexpr std::uint8_t kFlagSeen = 1U << 0U;
    static constexpr std::uint8_t kFlagFlagged = 1U << 1U;
    static constexpr std::uint8_t kFlagHasAttachment = 1U << 2U;

    std::uint64_t accountId{0ULL};
    std::uint64_t messageUid{0ULL};
    std::uint64_t timestampUtcSec{0ULL};
    std::uint8_t flags{0U};
    foundation::StaticString<kMaxSenderBytes> sender{};
    foundation::StaticString<kMaxSubjectBytes> subject{};
    foundation::StaticString<kMaxSnippetBytes> snippet{};
};

/// @brief Syndicated RSS/Atom article entry pushed by the companion bridge.
struct RssItemMessage
{
    static constexpr std::size_t kMaxTitleBytes = 127U;
    static constexpr std::size_t kMaxUrlBytes = 191U;
    static constexpr std::size_t kMaxSummaryBytes = 255U;

    std::uint64_t feedId{0ULL};
    std::uint64_t articleId{0ULL};
    std::uint64_t publishedUtcSec{0ULL};
    std::uint16_t readMinutes{1U};
    foundation::StaticString<kMaxTitleBytes> title{};
    foundation::StaticString<kMaxUrlBytes> url{};
    foundation::StaticString<kMaxSummaryBytes> summary{};
};

/// @brief Incremental token fragment for a streaming assistant response.
struct AiChunkMessage
{
    static constexpr std::size_t kMaxTokenBytes = 511U;

    std::uint64_t requestId{0ULL};
    std::uint32_t chunkIndex{0U};
    bool isFinal{false};
    foundation::StaticString<kMaxTokenBytes> tokenText{};
};

/// @brief Single chunk of an encrypted device backup snapshot.
struct BackupChunkMessage
{
    static constexpr std::size_t kMaxCiphertextBytes = 2048U;

    std::uint64_t snapshotId{0ULL};
    std::uint32_t chunkIndex{0U};
    std::uint32_t totalChunks{0U};
    std::uint32_t plaintextBytes{0U};
    std::span<const std::uint8_t> ciphertext{};
};

/// @brief Bounds-checked little-endian payload codecs for companion bridge messages.
class BridgeMessageCodec
{
public:
    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeTelegramDigest(const TelegramDigestMessage& msg,
                         std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<TelegramDigestMessage>
    DecodeTelegramDigest(std::span<const std::uint8_t> payload) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeMailDigest(const MailDigestMessage& msg, std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<MailDigestMessage>
    DecodeMailDigest(std::span<const std::uint8_t> payload) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeRssItem(const RssItemMessage& msg, std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<RssItemMessage>
    DecodeRssItem(std::span<const std::uint8_t> payload) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeAiChunk(const AiChunkMessage& msg, std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<AiChunkMessage>
    DecodeAiChunk(std::span<const std::uint8_t> payload) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeBackupChunk(const BackupChunkMessage& msg, std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<BackupChunkMessage>
    DecodeBackupChunk(std::span<const std::uint8_t> payload) noexcept;
};

} // namespace gbx::api::companion
