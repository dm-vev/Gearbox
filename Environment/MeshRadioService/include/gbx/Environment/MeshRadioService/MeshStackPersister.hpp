/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   MeshStackPersister.hpp
 *
 * CheckpointEnvelope-sealed persister for active mesh protocol stack state
 * plus opaque MeshCore and Meshtastic state blobs. Zero heap allocation.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/MeshRadio/MeshProtocol.hpp"
#include "gbx/Api/MeshRadio/ModemPreset.hpp"
#include "gbx/Api/MeshRadio/RadioRegion.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::foundation
{
class BinaryReader;
class BinaryWriter;
} // namespace gbx::foundation

namespace gbx::environment::mesh_radio_service
{

/// Serializable snapshot of active radio config and per-protocol state blobs.
struct MeshStackSnapshot
{
    static constexpr std::size_t kMaxStackBlobBytes = 256U;

    api::mesh_radio::MeshProtocolKind activeProtocol{api::mesh_radio::MeshProtocolKind::MeshCore};
    api::mesh_radio::RadioRegionCode activeRegion{api::mesh_radio::RadioRegionCode::Eu868};
    api::mesh_radio::ModemPresetKind activePreset{
        api::mesh_radio::ModemPresetKind::MeshCoreStandard};
    std::uint32_t centerFreqHz{869525000U};
    std::int8_t txPowerDbm{14};
    std::uint32_t nextPacketId{1U};
    std::uint32_t switchCount{0U};
    std::uint16_t meshCoreBlobLen{0U};
    std::array<std::uint8_t, kMaxStackBlobBytes> meshCoreBlob{};
    std::uint16_t meshtasticBlobLen{0U};
    std::array<std::uint8_t, kMaxStackBlobBytes> meshtasticBlob{};

    [[nodiscard]] std::span<const std::uint8_t> MeshCoreBlobSpan() const noexcept
    {
        return std::span<const std::uint8_t>{meshCoreBlob.data(), meshCoreBlobLen};
    }

    [[nodiscard]] std::span<const std::uint8_t> MeshtasticBlobSpan() const noexcept
    {
        return std::span<const std::uint8_t>{meshtasticBlob.data(), meshtasticBlobLen};
    }
};

/// CheckpointEnvelope-sealed persister for active protocol stack state plus
/// MeshCore and Meshtastic opaque state blobs.
class MeshStackPersister
{
public:
    static constexpr std::uint32_t kCheckpointMagic = 0x50534D47U;
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;
    static constexpr std::size_t kHeaderPayloadBytes = 20U;
    static constexpr std::size_t kMaxSerializedPayloadBytes =
        kHeaderPayloadBytes + 2U * MeshStackSnapshot::kMaxStackBlobBytes;
    static constexpr std::size_t kMaxCheckpointBytes =
        foundation::CheckpointHeader::kEncodedBytes + kMaxSerializedPayloadBytes;

    [[nodiscard]] static foundation::Status
    ValidateSnapshot(const MeshStackSnapshot& snapshot) noexcept;

    [[nodiscard]] static foundation::Status EncodeProtoBlob(std::uint32_t localNodeNum,
                                                            std::uint64_t dedupTtlMs,
                                                            std::uint64_t duplicatesDropped,
                                                            std::span<std::uint8_t> dst,
                                                            std::uint16_t& outLen) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    SaveState(const MeshStackSnapshot& snapshot, std::span<std::uint8_t> destination,
              std::span<std::uint8_t> scratch) noexcept;

    [[nodiscard]] static foundation::Status LoadState(std::span<const std::uint8_t> envelopeBytes,
                                                      MeshStackSnapshot& outSnapshot) noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    SaveWithBlobs(MeshStackSnapshot& snap, std::uint32_t localNodeNum, std::uint64_t mcTtlMs,
                  std::uint64_t mcDrops, std::uint64_t mtTtlMs, std::uint64_t mtDrops,
                  std::span<std::uint8_t> destination, std::span<std::uint8_t> scratch) noexcept;

private:
    [[nodiscard]] static foundation::Status WriteSnapshot(foundation::BinaryWriter& writer,
                                                          const MeshStackSnapshot& snap) noexcept;
    [[nodiscard]] static foundation::Status ReadSnapshot(foundation::BinaryReader& reader,
                                                         MeshStackSnapshot& outSnap) noexcept;
};

} // namespace gbx::environment::mesh_radio_service
