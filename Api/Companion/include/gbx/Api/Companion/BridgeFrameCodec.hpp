/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   BridgeFrameCodec.hpp
 *
 * Wire framing codec for the host companion bridge protocol. Validates magic,
 * schema version, message type, bounded payload length, and trailing IEEE
 * CRC-32 with zero heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::companion
{

/// @brief Identifies the logical message carried inside a companion bridge frame.
enum class BridgeMessageType : std::uint16_t
{
    Hello = 1U,           ///< Initial client capability handshake.
    HelloAck = 2U,        ///< Bridge handshake acknowledgement.
    Ping = 3U,            ///< Liveness probe request.
    Pong = 4U,            ///< Liveness probe response.
    TelegramDigest = 10U, ///< Compact Telegram message summary.
    MailDigest = 11U,     ///< Compact email header/snippet summary.
    RssItem = 12U,        ///< Syndicated feed entry.
    AiChunk = 13U,        ///< Streaming assistant token chunk.
    BackupChunk = 14U,    ///< Encrypted snapshot chunk.
    OutboxPush = 20U,     ///< Device-to-bridge outbound command/payload.
    OutboxAck = 21U,      ///< Bridge acknowledgement for outbound item.
};

/// @brief Decoded view over a validated bridge wire frame (payload borrows caller buffer).
struct BridgeFrame
{
    BridgeMessageType msgType{BridgeMessageType::Ping}; ///< Validated message type.
    std::uint32_t seqId{0U};                            ///< Monotonic sender sequence ID.
    std::span<const std::uint8_t> payload{};            ///< Borrowed payload slice.
};

/// @brief Little-endian framed wire codec for gearbox-bridge:
///   [0..3]   u32 magic ("GRBX" = 0x58425247)
///   [4..5]   u16 version (1)
///   [6..7]   u16 msgType (BridgeMessageType)
///   [8..11]  u32 seqId
///   [12..15] u32 payloadLen (<= kMaxPayloadBytes)
///   [16..]   u8[payloadLen] payload
///   [end-4]  u32 IEEE CRC-32 over header + payload
class BridgeFrameCodec
{
public:
    static constexpr std::uint32_t kMagic = 0x58425247U;
    static constexpr std::uint16_t kVersion = 1U;
    static constexpr std::size_t kHeaderBytes = 16U;
    static constexpr std::size_t kTrailerBytes = 4U;
    static constexpr std::size_t kMinFrameBytes = kHeaderBytes + kTrailerBytes;
    static constexpr std::size_t kMaxPayloadBytes = 4096U;
    static constexpr std::size_t kMaxFrameBytes = kMinFrameBytes + kMaxPayloadBytes;

    /// @brief Returns true if @p rawType matches a known BridgeMessageType enumerator.
    [[nodiscard]] static constexpr bool IsValidMessageType(std::uint16_t rawType) noexcept
    {
        switch (static_cast<BridgeMessageType>(rawType))
        {
        case BridgeMessageType::Hello:
        case BridgeMessageType::HelloAck:
        case BridgeMessageType::Ping:
        case BridgeMessageType::Pong:
        case BridgeMessageType::TelegramDigest:
        case BridgeMessageType::MailDigest:
        case BridgeMessageType::RssItem:
        case BridgeMessageType::AiChunk:
        case BridgeMessageType::BackupChunk:
        case BridgeMessageType::OutboxPush:
        case BridgeMessageType::OutboxAck:
            return true;
        }
        return false;
    }

    /// @brief Returns total wire bytes required for a frame with @p payloadBytes of payload.
    [[nodiscard]] static constexpr std::size_t EncodedSize(std::size_t payloadBytes) noexcept
    {
        return kMinFrameBytes + payloadBytes;
    }

    /// @brief Encodes a framed message with trailing CRC-32 into @p destination.
    [[nodiscard]] static foundation::Expected<std::size_t>
    Encode(BridgeMessageType msgType, std::uint32_t seqId, std::span<const std::uint8_t> payload,
           std::span<std::uint8_t> destination) noexcept;

    /// @brief Validates header, bounds, and CRC-32, returning a zero-copy BridgeFrame view.
    [[nodiscard]] static foundation::Expected<BridgeFrame>
    Decode(std::span<const std::uint8_t> wireBytes) noexcept;
};

} // namespace gbx::api::companion
