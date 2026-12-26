/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   BridgeMessageCodec.cpp
 *
 * Bounds-checked little-endian payload codec implementations for companion
 * bridge messages. Rejects trailing bytes and oversized fields deterministically.
 */

#include "gbx/Api/Companion/BridgeMessageCodec.hpp"

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"

namespace gbx::api::companion
{
namespace
{

template <std::size_t Capacity>
[[nodiscard]] foundation::Status ReadBoundedString(foundation::BinaryReader& reader,
                                                   foundation::StaticString<Capacity>& out,
                                                   bool trimWhitespace = false) noexcept
{
    const auto text = reader.ReadLengthPrefixedString();
    if (!text.has_value())
    {
        return text.error();
    }
    const std::string_view value =
        trimWhitespace ? foundation::AsciiText::TrimWhitespace(text.value()) : text.value();
    if (value.size() > Capacity || !out.assign(value))
    {
        return foundation::StatusCode::MessageTooLarge;
    }
    return foundation::Status::ok();
}

[[nodiscard]] foundation::Expected<std::size_t>
FinishWrite(bool ok, const foundation::BinaryWriter& writer) noexcept
{
    if (!ok || !writer.GetStatus().is_ok())
    {
        return foundation::unexpected(
            writer.GetStatus().is_ok() ? foundation::Status{foundation::StatusCode::InternalError}
                                       : writer.GetStatus());
    }
    return writer.BytesWritten();
}

[[nodiscard]] bool WriteDigestHeader(foundation::BinaryWriter& writer, std::uint64_t primaryId,
                                     std::uint64_t secondaryId, std::uint64_t timestampUtcSec,
                                     std::uint8_t flags) noexcept
{
    return writer.WriteU64(primaryId).is_ok() && writer.WriteU64(secondaryId).is_ok() &&
           writer.WriteU64(timestampUtcSec).is_ok() && writer.WriteU8(flags).is_ok();
}

[[nodiscard]] foundation::Status ReadDigestHeader(foundation::BinaryReader& reader,
                                                  std::uint64_t& primaryId,
                                                  std::uint64_t& secondaryId,
                                                  std::uint64_t& timestampUtcSec,
                                                  std::uint8_t& flags) noexcept
{
    const auto p = reader.ReadU64();
    const auto s = reader.ReadU64();
    const auto ts = reader.ReadU64();
    const auto f = reader.ReadU8();
    if (!p.has_value() || !s.has_value() || !ts.has_value() || !f.has_value())
    {
        return foundation::StatusCode::MalformedPayload;
    }
    primaryId = p.value();
    secondaryId = s.value();
    timestampUtcSec = ts.value();
    flags = f.value();
    return foundation::Status::ok();
}

} // namespace

foundation::Expected<std::size_t>
BridgeMessageCodec::EncodeTelegramDigest(const TelegramDigestMessage& msg,
                                         std::span<std::uint8_t> destination) noexcept
{
    foundation::BinaryWriter writer{destination};
    const bool ok =
        WriteDigestHeader(writer, msg.dialogId, msg.messageId, msg.timestampUtcSec, msg.flags) &&
        writer.WriteLengthPrefixedString(msg.sender.view()).is_ok() &&
        writer.WriteLengthPrefixedString(msg.preview.view()).is_ok();
    return FinishWrite(ok, writer);
}

foundation::Expected<TelegramDigestMessage>
BridgeMessageCodec::DecodeTelegramDigest(std::span<const std::uint8_t> payload) noexcept
{
    foundation::BinaryReader reader{payload};
    TelegramDigestMessage out{};
    if (const auto st =
            ReadDigestHeader(reader, out.dialogId, out.messageId, out.timestampUtcSec, out.flags);
        !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = ReadBoundedString(reader, out.sender); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = ReadBoundedString(reader, out.preview); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    // Enforce trailing-byte rejection so truncated or padded payloads fail cleanly.
    if (!reader.IsAtEnd())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return out;
}

foundation::Expected<std::size_t>
BridgeMessageCodec::EncodeMailDigest(const MailDigestMessage& msg,
                                     std::span<std::uint8_t> destination) noexcept
{
    foundation::BinaryWriter writer{destination};
    const bool ok =
        WriteDigestHeader(writer, msg.accountId, msg.messageUid, msg.timestampUtcSec, msg.flags) &&
        writer.WriteLengthPrefixedString(msg.sender.view()).is_ok() &&
        writer.WriteLengthPrefixedString(msg.subject.view()).is_ok() &&
        writer.WriteLengthPrefixedString(msg.snippet.view()).is_ok();
    return FinishWrite(ok, writer);
}

foundation::Expected<MailDigestMessage>
BridgeMessageCodec::DecodeMailDigest(std::span<const std::uint8_t> payload) noexcept
{
    foundation::BinaryReader reader{payload};
    MailDigestMessage out{};
    if (const auto st =
            ReadDigestHeader(reader, out.accountId, out.messageUid, out.timestampUtcSec, out.flags);
        !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = ReadBoundedString(reader, out.sender, true); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = ReadBoundedString(reader, out.subject); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = ReadBoundedString(reader, out.snippet); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    // Enforce trailing-byte rejection so truncated or padded payloads fail cleanly.
    if (!reader.IsAtEnd())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return out;
}

foundation::Expected<std::size_t>
BridgeMessageCodec::EncodeRssItem(const RssItemMessage& msg,
                                  std::span<std::uint8_t> destination) noexcept
{
    foundation::BinaryWriter writer{destination};
    const bool ok = writer.WriteU64(msg.feedId).is_ok() && writer.WriteU64(msg.articleId).is_ok() &&
                    writer.WriteU64(msg.publishedUtcSec).is_ok() &&
                    writer.WriteU16(msg.readMinutes).is_ok() &&
                    writer.WriteLengthPrefixedString(msg.title.view()).is_ok() &&
                    writer.WriteLengthPrefixedString(msg.url.view()).is_ok() &&
                    writer.WriteLengthPrefixedString(msg.summary.view()).is_ok();
    return FinishWrite(ok, writer);
}

foundation::Expected<RssItemMessage>
BridgeMessageCodec::DecodeRssItem(std::span<const std::uint8_t> payload) noexcept
{
    foundation::BinaryReader reader{payload};
    const auto feedId = reader.ReadU64();
    const auto articleId = reader.ReadU64();
    const auto published = reader.ReadU64();
    const auto readMinutes = reader.ReadU16();
    if (!feedId.has_value() || !articleId.has_value() || !published.has_value() ||
        !readMinutes.has_value())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    RssItemMessage out{feedId.value(), articleId.value(), published.value(), readMinutes.value()};
    if (const auto st = ReadBoundedString(reader, out.title); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = ReadBoundedString(reader, out.url, true); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = ReadBoundedString(reader, out.summary); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    // Enforce trailing-byte rejection so truncated or padded payloads fail cleanly.
    if (!reader.IsAtEnd())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return out;
}

foundation::Expected<std::size_t>
BridgeMessageCodec::EncodeAiChunk(const AiChunkMessage& msg,
                                  std::span<std::uint8_t> destination) noexcept
{
    foundation::BinaryWriter writer{destination};
    const bool ok = writer.WriteU64(msg.requestId).is_ok() &&
                    writer.WriteU32(msg.chunkIndex).is_ok() &&
                    writer.WriteU8(msg.isFinal ? 1U : 0U).is_ok() &&
                    writer.WriteLengthPrefixedString(msg.tokenText.view()).is_ok();
    return FinishWrite(ok, writer);
}

foundation::Expected<AiChunkMessage>
BridgeMessageCodec::DecodeAiChunk(std::span<const std::uint8_t> payload) noexcept
{
    foundation::BinaryReader reader{payload};
    const auto requestId = reader.ReadU64();
    const auto chunkIndex = reader.ReadU32();
    const auto rawFinal = reader.ReadU8();
    if (!requestId.has_value() || !chunkIndex.has_value() || !rawFinal.has_value() ||
        rawFinal.value() > 1U)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    AiChunkMessage out{requestId.value(), chunkIndex.value(), rawFinal.value() == 1U};
    if (const auto st = ReadBoundedString(reader, out.tokenText); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    // Enforce trailing-byte rejection so truncated or padded payloads fail cleanly.
    if (!reader.IsAtEnd())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return out;
}

foundation::Expected<std::size_t>
BridgeMessageCodec::EncodeBackupChunk(const BackupChunkMessage& msg,
                                      std::span<std::uint8_t> destination) noexcept
{
    if (msg.totalChunks == 0U || msg.chunkIndex >= msg.totalChunks)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (msg.ciphertext.size() > BackupChunkMessage::kMaxCiphertextBytes)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MessageTooLarge});
    }

    foundation::BinaryWriter writer{destination};
    const bool ok =
        writer.WriteU64(msg.snapshotId).is_ok() && writer.WriteU32(msg.chunkIndex).is_ok() &&
        writer.WriteU32(msg.totalChunks).is_ok() && writer.WriteU32(msg.plaintextBytes).is_ok() &&
        writer.WriteU16(static_cast<std::uint16_t>(msg.ciphertext.size())).is_ok() &&
        writer.WriteBytes(msg.ciphertext).is_ok();
    return FinishWrite(ok, writer);
}

foundation::Expected<BackupChunkMessage>
BridgeMessageCodec::DecodeBackupChunk(std::span<const std::uint8_t> payload) noexcept
{
    foundation::BinaryReader reader{payload};
    const auto snapshotId = reader.ReadU64();
    const auto chunkIndex = reader.ReadU32();
    const auto totalChunks = reader.ReadU32();
    const auto plaintextBytes = reader.ReadU32();
    const auto cipherLen = reader.ReadU16();
    if (!snapshotId.has_value() || !chunkIndex.has_value() || !totalChunks.has_value() ||
        !plaintextBytes.has_value() || !cipherLen.has_value() || totalChunks.value() == 0U ||
        chunkIndex.value() >= totalChunks.value())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    if (cipherLen.value() > BackupChunkMessage::kMaxCiphertextBytes)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MessageTooLarge});
    }
    const auto cipherSpan = reader.SliceBytes(cipherLen.value());
    if (!cipherSpan.has_value() || !reader.IsAtEnd())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return BackupChunkMessage{snapshotId.value(), chunkIndex.value(), totalChunks.value(),
                              plaintextBytes.value(), cipherSpan.value()};
}

} // namespace gbx::api::companion
