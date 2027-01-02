/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   MeshNodeDirectory.hpp
 *
 * Fixed 64-slot dual-protocol mesh node directory with TOFU key-conflict
 * preservation, favorite-preserving stale eviction, and checkpoint persistence.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/MeshRadio/NodeRecord.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::foundation
{
class BinaryReader;
class BinaryWriter;
} // namespace gbx::foundation

namespace gbx::api::mesh_radio
{

/// @brief Fixed 64-slot dual-protocol node table with TOFU key-conflict preservation,
/// favorite-preserving stale purge, and CheckpointEnvelope persistence.
class MeshNodeDirectory
{
public:
    static constexpr std::size_t kCapacity = 64U;
    static constexpr std::uint32_t kCheckpointMagic = 0x444E4D47U;
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;
    static constexpr std::size_t kEntryMaxWireBytes = 152U;
    static constexpr std::size_t kMaxSerializedPayloadBytes = 4U + kCapacity * kEntryMaxWireBytes;
    static constexpr std::size_t kMaxCheckpointBytes =
        foundation::CheckpointHeader::kEncodedBytes + kMaxSerializedPayloadBytes;

    MeshNodeDirectory() noexcept = default;

    [[nodiscard]] foundation::Expected<KeyTrustState> Upsert(const NodeRecord& record) noexcept;

    [[nodiscard]] const NodeRecord* FindByIdentity(const NodeIdentity& identity) const noexcept
    {
        const std::size_t idx = IndexOfIdentity(identity);
        return (idx < m_count) ? &m_nodes[idx] : nullptr;
    }
    [[nodiscard]] const NodeRecord* FindByNodeNumber32(NodeNumber32 nodeNum) const noexcept
    {
        for (std::size_t i = 0U; i < m_count; ++i)
        {
            if (m_nodes[i].identity.node_number_32() == nodeNum)
            {
                return &m_nodes[i];
            }
        }
        return nullptr;
    }

    [[nodiscard]] foundation::Status SetFavorite(const NodeIdentity& identity,
                                                 bool favorite) noexcept;
    [[nodiscard]] foundation::Status SetIgnored(const NodeIdentity& identity,
                                                bool ignored) noexcept;
    [[nodiscard]] foundation::Status SetTrustState(const NodeIdentity& identity,
                                                   KeyTrustState trustState) noexcept;

    /// @brief Purges non-favorite nodes unheard longer than @p maxAgeSec; returns purged count.
    [[nodiscard]] std::uint32_t PurgeStale(std::int64_t nowSec, std::int64_t maxAgeSec) noexcept;

    // Borrowed until the next mutation. The caller holds the radio lock during traversal.
    [[nodiscard]] std::span<const NodeRecord> Records() const noexcept
    {
        return {m_nodes.data(), m_count};
    }
    [[nodiscard]] std::size_t Snapshot(std::span<NodeRecord> outNodes,
                                       foundation::Optional<MeshProtocolKind> protocolFilter =
                                           foundation::kNullOpt) const noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination,
                   std::span<std::uint8_t> scratch) const noexcept;

    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept;

    void Clear() noexcept
    {
        m_nodes.fill(NodeRecord{});
        m_count = 0U;
    }

    [[nodiscard]] std::size_t Count() const noexcept { return m_count; }
    [[nodiscard]] std::size_t FavoriteCount() const noexcept
    {
        std::size_t n = 0U;
        for (std::size_t i = 0U; i < m_count; ++i)
        {
            n += m_nodes[i].is_favorite ? 1U : 0U;
        }
        return n;
    }
    [[nodiscard]] std::size_t KeyConflictCount() const noexcept
    {
        std::size_t n = 0U;
        for (std::size_t i = 0U; i < m_count; ++i)
        {
            n += (m_nodes[i].identity.trust_state() == KeyTrustState::KeyConflictAlert) ? 1U : 0U;
        }
        return n;
    }

private:
    [[nodiscard]] std::size_t IndexOfIdentity(const NodeIdentity& identity) const noexcept;
    [[nodiscard]] std::size_t FindOldestNonFavoriteIndex() const noexcept;
    static void MergeRecord(NodeRecord& dst, const NodeRecord& src, KeyTrustState trust) noexcept;
    [[nodiscard]] static foundation::Status WriteRecord(foundation::BinaryWriter& writer,
                                                        const NodeRecord& record) noexcept;
    [[nodiscard]] static foundation::Status ReadRecord(foundation::BinaryReader& reader,
                                                       NodeRecord& outRecord) noexcept;

    std::array<NodeRecord, kCapacity> m_nodes{};
    std::size_t m_count{0U};
};

} // namespace gbx::api::mesh_radio
