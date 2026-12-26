/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Services (World1)
 * Module: GbxEnvironment
 * File:   MeshRelayEngine.hpp
 *
 * Encrypted MeshCore and Meshtastic TX/RX coordinator, relay flooder, and protocol switcher.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Api/MeshRadio/DuplicateFilter.hpp"
#include "gbx/Api/MeshRadio/MeshChannelCrypto.hpp"
#include "gbx/Api/MeshRadio/MeshCoreCodec.hpp"
#include "gbx/Api/MeshRadio/MeshNodeDirectory.hpp"
#include "gbx/Api/MeshRadio/MeshProtocol.hpp"
#include "gbx/Api/MeshRadio/MeshtasticCodec.hpp"
#include "gbx/Api/MeshRadio/MeshtasticProtoCodec.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::mesh_radio_service
{

// Published GPS coordinate extracted from received LoRa mesh Position beacons
// for live pin plotting in OfflineMaps.
struct MeshGpsCoordinateEvent
{
    api::mesh_radio::MeshProtocolKind protocol{api::mesh_radio::MeshProtocolKind::Meshtastic};
    std::uint32_t nodeNum32{0U};
    std::int32_t latitudeE7{0};
    std::int32_t longitudeE7{0};
    std::int32_t altitudeMeters{0};
    std::int16_t rssiDbm{-140};
    std::int8_t snrQuarterDb{0};
    std::uint8_t hopsAway{0U};
    std::uint64_t receivedAtMs{0ULL};
};

struct MeshChannelSlot
{
    static constexpr std::size_t kMaxNameBytes = 16U;

    foundation::StaticString<kMaxNameBytes> name{};
    std::array<std::uint8_t, 32U> psk{};
    std::uint8_t pskLen{0U};
    std::uint8_t channelHash{0U};
    bool active{false};

    [[nodiscard]] std::span<const std::uint8_t> PskSpan() const noexcept
    {
        return std::span<const std::uint8_t>{psk.data(), pskLen};
    }
};

struct MeshRelayResult
{
    bool acceptedForLocal{false};
    bool shouldRelay{false};
    bool duplicateDropped{false};
    bool decryptFailed{false};
    bool positionPublished{false};
    std::size_t relayWireBytes{0U};
    std::uint32_t senderNode32{0U};
    std::uint32_t packetId{0U};
    foundation::StaticString<192U> decodedText{};
};

// Dual-stack MeshCore + Meshtastic encrypted framing, multi-hop flooding/relay with dedup,
// live RSSI/SNR node directory tracking, and OfflineMaps GPS coordinate publisher.
class MeshRelayEngine
{
public:
    static constexpr std::size_t kMaxChannels = 4U;
    static constexpr std::size_t kMaxGpsEvents = 16U;

    explicit MeshRelayEngine(std::uint32_t localNodeNum = 0x10000001U) noexcept;

    [[nodiscard]] foundation::Status SetLocalNode(std::uint32_t localNodeNum) noexcept;
    void SetRelayEnabled(bool enabled) noexcept { m_relayEnabled = enabled; }
    [[nodiscard]] bool IsRelayEnabled() const noexcept { return m_relayEnabled; }

    [[nodiscard]] foundation::Status
    ConfigureChannel(std::size_t slotIndex, std::string_view name,
                     std::span<const std::uint8_t> rawPsk) noexcept;

    [[nodiscard]] foundation::Status
    HotSwitchProtocol(api::mesh_radio::MeshProtocolKind nextProtocol) noexcept;

    [[nodiscard]] api::mesh_radio::MeshProtocolKind ActiveProtocol() const noexcept
    {
        return m_activeProtocol;
    }
    [[nodiscard]] std::uint32_t HotSwitchCount() const noexcept { return m_hotSwitchCount; }

    [[nodiscard]] foundation::Expected<std::size_t>
    EncodeMeshtasticText(std::size_t channelSlot, std::uint32_t toNode, std::uint32_t packetId,
                         std::uint8_t hopLimit, bool wantAck, std::string_view text,
                         std::span<std::uint8_t> outWire) const noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    EncodeMeshtasticPosition(std::size_t channelSlot, std::uint32_t packetId, std::uint8_t hopLimit,
                             const api::mesh_radio::MeshtasticPositionProto& pos,
                             std::span<std::uint8_t> outWire) const noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    EncodeMeshCoreEncrypted(std::size_t channelSlot, std::uint32_t packetId, std::string_view text,
                            bool floodRoute, std::span<std::uint8_t> outWire) const noexcept;

    [[nodiscard]] foundation::Expected<MeshRelayResult>
    ProcessIncomingWire(std::span<const std::uint8_t> wireBytes, std::int16_t rssiDbm,
                        std::int8_t snrQuarterDb, std::uint64_t nowMs,
                        std::span<std::uint8_t> outRelayWire) noexcept;

    [[nodiscard]] bool PopGpsEvent(MeshGpsCoordinateEvent& outEvent) noexcept;
    [[nodiscard]] const api::mesh_radio::MeshNodeDirectory& NodeDirectory() const noexcept
    {
        return m_nodeDir;
    }
    [[nodiscard]] api::mesh_radio::MeshNodeDirectory& MutableNodeDirectory() noexcept
    {
        return m_nodeDir;
    }
    [[nodiscard]] std::uint64_t RelayedPacketCount() const noexcept { return m_relayedCount; }

private:
    void PushGpsEvent(const MeshGpsCoordinateEvent& ev) noexcept;
    void UpdateNodeTelemetry(std::uint32_t senderNode, api::mesh_radio::MeshProtocolKind proto,
                             std::uint8_t hopsAway, std::int16_t rssiDbm, std::int8_t snrQuarterDb,
                             std::uint64_t nowMs,
                             const api::mesh_radio::MeshtasticPositionProto* pos) noexcept;

    [[nodiscard]] foundation::Expected<MeshRelayResult>
    HandleMeshtasticWire(std::span<const std::uint8_t> wireBytes, std::int16_t rssiDbm,
                         std::int8_t snrQuarterDb, std::uint64_t nowMs,
                         std::span<std::uint8_t> outRelayWire) noexcept;

    [[nodiscard]] foundation::Expected<MeshRelayResult>
    HandleMeshCoreWire(std::span<const std::uint8_t> wireBytes, std::int16_t rssiDbm,
                       std::int8_t snrQuarterDb, std::uint64_t nowMs,
                       std::span<std::uint8_t> outRelayWire) noexcept;

    std::uint32_t m_localNodeNum{0x10000001U};
    api::mesh_radio::MeshProtocolKind m_activeProtocol{
        api::mesh_radio::MeshProtocolKind::Meshtastic};
    bool m_relayEnabled{true};
    std::uint32_t m_hotSwitchCount{0U};
    std::uint64_t m_relayedCount{0ULL};
    std::array<MeshChannelSlot, kMaxChannels> m_channels{};
    api::mesh_radio::DuplicateFilter m_meshCoreDedup{};
    api::mesh_radio::DuplicateFilter m_meshtasticDedup{};
    api::mesh_radio::MeshNodeDirectory m_nodeDir{};
    std::array<MeshGpsCoordinateEvent, kMaxGpsEvents> m_gpsRing{};
    std::size_t m_gpsHead{0U};
    std::size_t m_gpsCount{0U};
};

} // namespace gbx::environment::mesh_radio_service
