/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   MeshtasticCodec.hpp
 *
 * Compact Meshtastic LoRa wire codec with bit-packed hop/ACK/MQTT flags,
 * 232-byte payload cap matching the 255-byte radio FIFO limit, and IEEE CRC-32.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::mesh_radio
{

/// @brief Unpacked hop limit, ACK request, and MQTT relay flags from a Meshtastic header.
struct MeshtasticFlags
{
    std::uint8_t hopLimit{3U};
    bool wantAck{false};
    bool viaMqtt{false};
    std::uint8_t hopStart{3U};
};

/// @brief Fixed-capacity decoded Meshtastic LoRa packet.
struct MeshtasticPacket
{
    static constexpr std::size_t kMaxPayloadBytes = 232U;

    std::uint32_t toNode{0xFFFFFFFFU};
    std::uint32_t fromNode{0U};
    std::uint32_t packetId{0U};
    MeshtasticFlags flags{};
    std::uint8_t channelHash{0U};
    std::uint8_t nextHop{0U};
    std::uint8_t relayNode{0U};
    std::uint8_t payloadLen{0U};
    std::array<std::uint8_t, kMaxPayloadBytes> payload{};

    [[nodiscard]] std::span<const std::uint8_t> PayloadSpan() const noexcept
    {
        return std::span<const std::uint8_t>{payload.data(), payloadLen};
    }
};

/// @brief Compact Meshtastic LoRa header bit-packing codec (232B payload cap, 255B FIFO max,
/// IEEE CRC-32 trailer).
class MeshtasticCodec
{
public:
    static constexpr std::size_t kHeaderBytes = 16U;
    static constexpr std::size_t kTrailerCrcBytes = 4U;
    static constexpr std::size_t kMaxPayloadBytes = 232U;
    static constexpr std::size_t kMaxLoraFifoBytes = 255U;
    static constexpr std::size_t kMinFrameBytes = kHeaderBytes + kTrailerCrcBytes;
    static constexpr std::size_t kMaxFrameBytes =
        kHeaderBytes + kMaxPayloadBytes + kTrailerCrcBytes;
    static constexpr std::uint8_t kMaxHopField = 7U;
    static constexpr std::uint8_t kPortTextMessage = 1U;
    static constexpr std::uint8_t kPortRoutingAck = 5U;

    static_assert(kMaxFrameBytes <= kMaxLoraFifoBytes);

    [[nodiscard]] static constexpr std::uint8_t PackFlags(const MeshtasticFlags& flags) noexcept
    {
        const auto limit = static_cast<std::uint8_t>(flags.hopLimit & 0x07U);
        const auto ack = static_cast<std::uint8_t>(flags.wantAck ? 0x08U : 0x00U);
        const auto mqtt = static_cast<std::uint8_t>(flags.viaMqtt ? 0x10U : 0x00U);
        const auto start = static_cast<std::uint8_t>((flags.hopStart & 0x07U) << 5U);
        return static_cast<std::uint8_t>(limit | ack | mqtt | start);
    }

    [[nodiscard]] static constexpr MeshtasticFlags UnpackFlags(std::uint8_t packed) noexcept
    {
        MeshtasticFlags flags{};
        flags.hopLimit = static_cast<std::uint8_t>(packed & 0x07U);
        flags.wantAck = (packed & 0x08U) != 0U;
        flags.viaMqtt = (packed & 0x10U) != 0U;
        flags.hopStart = static_cast<std::uint8_t>((packed >> 5U) & 0x07U);
        return flags;
    }

    [[nodiscard]] static constexpr std::size_t EncodedSize(std::size_t payloadLen) noexcept
    {
        return kHeaderBytes + payloadLen + kTrailerCrcBytes;
    }

    [[nodiscard]] static foundation::Status Validate(const MeshtasticPacket& packet) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    Encode(const MeshtasticPacket& packet, std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<MeshtasticPacket>
    Decode(std::span<const std::uint8_t> wireBytes) noexcept;

    [[nodiscard]] static foundation::Status SetPortPayload(MeshtasticPacket& packet,
                                                           std::uint8_t portNum,
                                                           std::span<const std::uint8_t> body,
                                                           bool validateUtf8) noexcept;

    [[nodiscard]] static foundation::Expected<std::span<const std::uint8_t>>
    ExtractPortPayload(const MeshtasticPacket& packet, std::uint8_t& outPortNum) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodePortWire(std::uint32_t fromNode, std::uint32_t toNode, std::uint32_t packetId,
                   std::uint8_t hopLimit, bool wantAck, std::uint8_t portNum,
                   std::span<const std::uint8_t> body, bool validateUtf8,
                   std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<std::span<const std::uint8_t>>
    DecodePortWire(std::span<const std::uint8_t> wireBytes, MeshtasticPacket& outPacket,
                   std::uint8_t& outPortNum, std::uint8_t& outHops) noexcept;
};

} // namespace gbx::api::mesh_radio
