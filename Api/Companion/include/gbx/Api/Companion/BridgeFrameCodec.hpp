#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::companion
{

enum class BridgeMessageType : std::uint16_t
{
    Hello = 1U,
    HelloAck = 2U,
    Ping = 3U,
    Pong = 4U,
    TelegramDigest = 10U,
    MailDigest = 11U,
    RssItem = 12U,
    AiChunk = 13U,
    BackupChunk = 14U,
    OutboxPush = 20U,
    OutboxAck = 21U,
};

struct BridgeFrame
{
    BridgeMessageType msgType{BridgeMessageType::Ping};
    std::uint32_t seqId{0U};
    std::span<const std::uint8_t> payload{};
};

// Little-endian framed wire protocol for gearbox-bridge:
//   [0..3]   u32 magic ("GRBX" = 0x58425247)
//   [4..5]   u16 version (1)
//   [6..7]   u16 msgType (BridgeMessageType)
//   [8..11]  u32 seqId
//   [12..15] u32 payloadLen (<= kMaxPayloadBytes)
//   [16..]   u8[payloadLen] payload
//   [end-4]  u32 IEEE CRC-32 over header + payload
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

    [[nodiscard]] static constexpr std::size_t EncodedSize(std::size_t payloadBytes) noexcept
    {
        return kMinFrameBytes + payloadBytes;
    }

    [[nodiscard]] static foundation::Expected<std::size_t>
    Encode(BridgeMessageType msgType, std::uint32_t seqId, std::span<const std::uint8_t> payload,
           std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<BridgeFrame>
    Decode(std::span<const std::uint8_t> wireBytes) noexcept;
};

} // namespace gbx::api::companion
