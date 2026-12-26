/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   MeshCoreCodec.hpp
 *
 * MeshCore v1 binary wire codec supporting repeater path hops, optional
 * transport codes, 184-byte payload cap, UTF-8 validation, and IEEE CRC-32.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::mesh_radio
{

/// @brief Routing mode packed into the low 2 bits of the MeshCore frame header.
enum class MeshCoreRouteType : std::uint8_t
{
    Flood = 0U,
    Direct = 1U,
    TransportFlood = 2U,
    TransportDirect = 3U,
};

/// @brief Logical payload category packed into bits [5:2] of the MeshCore frame header.
enum class MeshCorePayloadType : std::uint8_t
{
    Request = 0U,
    Response = 1U,
    TextMessage = 2U,
    Ack = 3U,
    Advert = 4U,
    GroupText = 5U,
    Path = 6U,
    Trace = 7U,
    RawCustom = 8U,
};

/// @brief Fixed-capacity decoded MeshCore v1 wire frame.
struct MeshCoreFrame
{
    static constexpr std::size_t kMaxPathHops = 64U;
    static constexpr std::size_t kMaxPayloadBytes = 184U;

    MeshCoreRouteType routeType{MeshCoreRouteType::Direct};
    MeshCorePayloadType payloadType{MeshCorePayloadType::TextMessage};
    std::uint8_t version{0U};
    std::uint32_t transportCode{0U};
    std::uint8_t pathLen{0U};
    std::array<std::uint8_t, kMaxPathHops> pathHashes{};
    std::uint8_t payloadLen{0U};
    std::array<std::uint8_t, kMaxPayloadBytes> payload{};

    [[nodiscard]] std::span<const std::uint8_t> PathSpan() const noexcept
    {
        return std::span<const std::uint8_t>{pathHashes.data(), pathLen};
    }

    [[nodiscard]] std::span<const std::uint8_t> PayloadSpan() const noexcept
    {
        return std::span<const std::uint8_t>{payload.data(), payloadLen};
    }
};

/// @brief Decoded direct text or ACK envelope carried inside a MeshCoreFrame payload.
struct MeshCoreDirectEnvelope
{
    static constexpr std::size_t kHeaderBytes = 13U;
    static constexpr std::uint8_t kFlagWantAck = 0x01U;
    static constexpr std::uint8_t kFlagIsAck = 0x02U;
    static constexpr std::size_t kMaxTextBytes = MeshCoreFrame::kMaxPayloadBytes - kHeaderBytes;

    std::uint32_t senderNode32{0U};
    std::uint32_t recipientNode32{0U};
    std::uint32_t packetId{0U};
    std::uint8_t flags{0U};
    std::uint8_t textLen{0U};
    std::array<char, kMaxTextBytes> text{};

    [[nodiscard]] std::string_view TextView() const noexcept
    {
        return std::string_view{text.data(), textLen};
    }

    [[nodiscard]] bool WantAck() const noexcept { return (flags & kFlagWantAck) != 0U; }
    [[nodiscard]] bool IsAck() const noexcept { return (flags & kFlagIsAck) != 0U; }
};

/// @brief MeshCore v1 binary wire codec with repeater path hops, 184B payload cap, and IEEE CRC-32.
class MeshCoreCodec
{
public:
    static constexpr std::uint8_t kVersionV1 = 0U;
    static constexpr std::size_t kTransportCodeBytes = 4U;
    static constexpr std::size_t kTrailerCrcBytes = 4U;
    static constexpr std::size_t kMinFrameBytes = 1U + 1U + 1U + kTrailerCrcBytes;
    static constexpr std::size_t kMaxFrameBytes =
        1U + kTransportCodeBytes + 1U + MeshCoreFrame::kMaxPathHops + 1U +
        MeshCoreFrame::kMaxPayloadBytes + kTrailerCrcBytes;

    [[nodiscard]] static constexpr bool HasTransportCode(MeshCoreRouteType route) noexcept
    {
        return route == MeshCoreRouteType::TransportFlood ||
               route == MeshCoreRouteType::TransportDirect;
    }

    [[nodiscard]] static constexpr bool IsValidRouteType(std::uint8_t rawRoute) noexcept
    {
        return rawRoute <= static_cast<std::uint8_t>(MeshCoreRouteType::TransportDirect);
    }

    [[nodiscard]] static constexpr bool IsValidPayloadType(std::uint8_t rawType) noexcept
    {
        return rawType <= static_cast<std::uint8_t>(MeshCorePayloadType::RawCustom);
    }

    [[nodiscard]] static constexpr std::uint8_t
    PackHeader(MeshCoreRouteType route, MeshCorePayloadType type, std::uint8_t version) noexcept
    {
        const auto r = static_cast<std::uint8_t>(static_cast<std::uint8_t>(route) & 0x03U);
        const auto t = static_cast<std::uint8_t>((static_cast<std::uint8_t>(type) & 0x0FU) << 2U);
        const auto v = static_cast<std::uint8_t>((version & 0x03U) << 6U);
        return static_cast<std::uint8_t>(r | t | v);
    }

    [[nodiscard]] static constexpr std::size_t EncodedSize(const MeshCoreFrame& frame) noexcept
    {
        const std::size_t transport = HasTransportCode(frame.routeType) ? kTransportCodeBytes : 0U;
        return 1U + transport + 1U + frame.pathLen + 1U + frame.payloadLen + kTrailerCrcBytes;
    }

    [[nodiscard]] static foundation::Status Validate(const MeshCoreFrame& frame) noexcept;
    [[nodiscard]] static foundation::Status AppendPathHop(MeshCoreFrame& frame,
                                                          std::uint8_t hopHash) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    Encode(const MeshCoreFrame& frame, std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<MeshCoreFrame>
    Decode(std::span<const std::uint8_t> wireBytes) noexcept;

    [[nodiscard]] static foundation::Status
    EncodeDirectEnvelope(const MeshCoreDirectEnvelope& envelope, MeshCoreFrame& outFrame) noexcept;

    [[nodiscard]] static foundation::Expected<MeshCoreDirectEnvelope>
    DecodeDirectEnvelope(const MeshCoreFrame& frame) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeDirectWire(std::uint32_t sender, std::uint32_t recipient, std::uint32_t packetId,
                     std::string_view utf8Text, bool wantAck, bool isAck,
                     std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<MeshCoreDirectEnvelope>
    DecodeDirectWire(std::span<const std::uint8_t> wireBytes, std::uint8_t& outHops) noexcept;

    [[nodiscard]] static bool IsValidUtf8(std::string_view text) noexcept;
};

} // namespace gbx::api::mesh_radio
