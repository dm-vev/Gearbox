/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — API Kit (World1)
 * Module: GbxApiMeshRadio
 * File:   MeshtasticProtoCodec.hpp
 *
 * Zero-heap protobuf wire encoder and decoder for Meshtastic Data and Position payloads.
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

// Meshtastic standard PortNum values (mesh.proto / portnums.proto).
enum class MeshtasticPortNum : std::uint32_t
{
    UnknownApp = 0U,
    TextMessageApp = 1U,
    PositionApp = 3U,
    NodeInfoApp = 4U,
    RoutingApp = 5U,
    TelemetryApp = 67U,
    TracerouteApp = 70U,
};

struct MeshtasticDataProto
{
    static constexpr std::size_t kMaxPayloadBytes = 220U;

    MeshtasticPortNum portNum{MeshtasticPortNum::UnknownApp};
    std::uint8_t payloadLen{0U};
    std::array<std::uint8_t, kMaxPayloadBytes> payload{};
    bool wantResponse{false};
    std::uint32_t dest{0U};
    std::uint32_t source{0U};
    std::uint32_t requestId{0U};

    [[nodiscard]] std::span<const std::uint8_t> PayloadSpan() const noexcept
    {
        return std::span<const std::uint8_t>{payload.data(), payloadLen};
    }
};

struct MeshtasticPositionProto
{
    std::int32_t latitudeI{0};
    std::int32_t longitudeI{0};
    std::int32_t altitudeMeters{0};
    std::uint32_t timeEpochSec{0U};
    std::uint32_t satsInView{0U};
};

// Zero-heap protobuf wire encoder/decoder for Meshtastic Data and Position messages.
class MeshtasticProtoCodec
{
public:
    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeData(const MeshtasticDataProto& msg, std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<MeshtasticDataProto>
    DecodeData(std::span<const std::uint8_t> wireBytes) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodePosition(const MeshtasticPositionProto& pos,
                   std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<MeshtasticPositionProto>
    DecodePosition(std::span<const std::uint8_t> wireBytes) noexcept;
};

} // namespace gbx::api::mesh_radio
