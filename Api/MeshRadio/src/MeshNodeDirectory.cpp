/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   MeshNodeDirectory.cpp
 *
 * Dual-protocol node directory with TOFU key-conflict preservation and staged
 * checkpoint restore via Foundation CheckpointEnvelope.
 */

#include "gbx/Api/MeshRadio/MeshNodeDirectory.hpp"

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"

namespace gbx::api::mesh_radio
{
namespace fnd = foundation;

std::size_t MeshNodeDirectory::IndexOfIdentity(const NodeIdentity& identity) const noexcept
{
    for (std::size_t i = 0U; i < m_count; ++i)
    {
        if (m_nodes[i].identity.matches_node_address(identity))
        {
            return i;
        }
    }
    return m_count;
}

std::size_t MeshNodeDirectory::FindOldestNonFavoriteIndex() const noexcept
{
    std::size_t victim = kCapacity;
    std::int64_t oldestSec = 0;
    for (std::size_t i = 0U; i < m_count; ++i)
    {
        if (m_nodes[i].is_favorite)
        {
            continue;
        }
        const std::int64_t seen = m_nodes[i].last_heard_utc.unix_seconds;
        if (victim == kCapacity || seen < oldestSec)
        {
            victim = i;
            oldestSec = seen;
        }
    }
    return victim;
}

void MeshNodeDirectory::MergeRecord(NodeRecord& dst, const NodeRecord& src,
                                    KeyTrustState trust) noexcept
{
    dst.protocol = src.protocol;
    dst.hops_away = src.hops_away;
    if (src.last_heard_utc.unix_seconds >= dst.last_heard_utc.unix_seconds)
    {
        dst.last_heard_utc = src.last_heard_utc;
    }
    dst.last_rssi_dbm = src.last_rssi_dbm;
    dst.last_snr_quarter_db = src.last_snr_quarter_db;
    // Preserve existing metadata when a key conflict is flagged (TOFU defense).
    if (trust == KeyTrustState::KeyConflictAlert)
    {
        return;
    }
    if (!src.short_name.empty())
    {
        dst.short_name = src.short_name;
    }
    if (!src.long_name.empty())
    {
        dst.long_name = src.long_name;
    }
    if (src.hardware_model != NodeHardwareModel::Unknown)
    {
        dst.hardware_model = src.hardware_model;
    }
    dst.role = src.role;
    dst.battery = src.battery.has_value() ? src.battery : dst.battery;
    dst.last_known_position =
        src.last_known_position.has_value() ? src.last_known_position : dst.last_known_position;
    dst.is_favorite = dst.is_favorite || src.is_favorite;
    dst.is_ignored = dst.is_ignored || src.is_ignored;
}

fnd::Expected<KeyTrustState> MeshNodeDirectory::Upsert(const NodeRecord& record) noexcept
{
    if (!record.identity.is_valid())
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::InvalidArgument});
    }
    const std::size_t idx = IndexOfIdentity(record.identity);
    if (idx < m_count)
    {
        const KeyTrustState trust = m_nodes[idx].identity.observe_peer_keys(record.identity);
        MergeRecord(m_nodes[idx], record, trust);
        return trust;
    }
    if (m_count < kCapacity)
    {
        m_nodes[m_count++] = record;
        return record.identity.trust_state();
    }
    const std::size_t victim = FindOldestNonFavoriteIndex();
    if (victim >= kCapacity)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::QueueFull});
    }
    m_nodes[victim] = record;
    return record.identity.trust_state();
}

fnd::Status MeshNodeDirectory::SetFavorite(const NodeIdentity& id, bool fav) noexcept
{
    const std::size_t idx = IndexOfIdentity(id);
    if (idx >= m_count)
    {
        return make_mesh_radio_status(MeshRadioError::NodeNotFound);
    }
    m_nodes[idx].is_favorite = fav;
    return fnd::Status::ok();
}

fnd::Status MeshNodeDirectory::SetIgnored(const NodeIdentity& id, bool ignored) noexcept
{
    const std::size_t idx = IndexOfIdentity(id);
    if (idx >= m_count)
    {
        return make_mesh_radio_status(MeshRadioError::NodeNotFound);
    }
    m_nodes[idx].is_ignored = ignored;
    return fnd::Status::ok();
}

fnd::Status MeshNodeDirectory::SetTrustState(const NodeIdentity& id, KeyTrustState state) noexcept
{
    const std::size_t idx = IndexOfIdentity(id);
    if (idx >= m_count)
    {
        return make_mesh_radio_status(MeshRadioError::NodeNotFound);
    }
    m_nodes[idx].identity.set_trust_state(state);
    return fnd::Status::ok();
}

std::uint32_t MeshNodeDirectory::PurgeStale(std::int64_t nowSec, std::int64_t maxAgeSec) noexcept
{
    std::uint32_t purged = 0U;
    std::size_t keep = 0U;
    for (std::size_t i = 0U; i < m_count; ++i)
    {
        const std::int64_t heard = m_nodes[i].last_heard_utc.unix_seconds;
        if (!m_nodes[i].is_favorite && nowSec > heard && (nowSec - heard) > maxAgeSec)
        {
            ++purged;
            continue;
        }
        m_nodes[keep++] = m_nodes[i];
    }
    m_count = keep;
    return purged;
}

std::size_t MeshNodeDirectory::Snapshot(std::span<NodeRecord> outNodes,
                                        fnd::Optional<MeshProtocolKind> filter) const noexcept
{
    std::size_t written = 0U;
    for (std::size_t i = 0U; i < m_count && written < outNodes.size(); ++i)
    {
        if (!filter.has_value() || m_nodes[i].protocol == filter.value())
        {
            outNodes[written++] = m_nodes[i];
        }
    }
    return written;
}

fnd::Status MeshNodeDirectory::WriteRecord(fnd::BinaryWriter& w, const NodeRecord& rec) noexcept
{
    const std::uint8_t kflags =
        static_cast<std::uint8_t>((rec.identity.has_ed25519_signing_key() ? 1U : 0U) |
                                  (rec.identity.has_x25519_encryption_key() ? 2U : 0U));
    const bool ok =
        w.WriteU32(rec.identity.node_number_32().raw()).is_ok() &&
        w.WriteU64(rec.identity.node_number_64().raw()).is_ok() && w.WriteU8(kflags).is_ok() &&
        ((kflags & 1U) == 0U || w.WriteBytes(rec.identity.ed25519_signing_public_key()).is_ok()) &&
        ((kflags & 2U) == 0U ||
         w.WriteBytes(rec.identity.x25519_encryption_public_key()).is_ok()) &&
        w.WriteU8(static_cast<std::uint8_t>(rec.identity.trust_state())).is_ok() &&
        w.WriteU8(static_cast<std::uint8_t>(rec.protocol)).is_ok() &&
        w.WriteU8(static_cast<std::uint8_t>(rec.role)).is_ok() &&
        w.WriteU8(rec.hops_away).is_ok() &&
        w.WriteU64(static_cast<std::uint64_t>(rec.last_heard_utc.unix_seconds)).is_ok() &&
        w.WriteU16(static_cast<std::uint16_t>(rec.last_rssi_dbm)).is_ok() &&
        w.WriteU8(static_cast<std::uint8_t>(rec.last_snr_quarter_db)).is_ok() &&
        w.WriteU8(rec.is_favorite ? 1U : 0U).is_ok() &&
        w.WriteU8(rec.is_ignored ? 1U : 0U).is_ok() &&
        w.WriteLengthPrefixedString(rec.short_name.view()).is_ok() &&
        w.WriteLengthPrefixedString(rec.long_name.view()).is_ok();
    return ok ? fnd::Status::ok() : w.GetStatus();
}

fnd::Status MeshNodeDirectory::ReadRecord(fnd::BinaryReader& r, NodeRecord& out) noexcept
{
    const auto n32 = r.ReadU32();
    const auto n64 = r.ReadU64();
    const auto kf = r.ReadU8();
    if (!n32.has_value() || !n64.has_value() || !kf.has_value() || (kf.value() & 0xFCU) != 0U)
    {
        return fnd::Status{fnd::StatusCode::MalformedPayload};
    }
    std::array<std::uint8_t, kEd25519PublicKeyBytes> ed{};
    std::array<std::uint8_t, kX25519PublicKeyBytes> xk{};
    const bool hasEd = (kf.value() & 1U) != 0U;
    const bool hasX = (kf.value() & 2U) != 0U;
    if ((hasEd && !r.ReadBytes(ed).is_ok()) || (hasX && !r.ReadBytes(xk).is_ok()))
    {
        return fnd::Status{fnd::StatusCode::MalformedPayload};
    }
    const auto trust = r.ReadU8();
    const auto proto = r.ReadU8();
    const auto role = r.ReadU8();
    const auto hops = r.ReadU8();
    const auto heard = r.ReadU64();
    const auto rssi = r.ReadU16();
    const auto snr = r.ReadU8();
    const auto fav = r.ReadU8();
    const auto ign = r.ReadU8();
    const auto sName = r.ReadLengthPrefixedString();
    const auto lName = r.ReadLengthPrefixedString();
    if (!trust || !proto || !role || !hops || !heard || !rssi || !snr || !fav || !ign || !sName ||
        !lName || *proto > 1U || *trust > 4U || *role > 5U || *fav > 1U || *ign > 1U)
    {
        return fnd::Status{fnd::StatusCode::MalformedPayload};
    }
    NodeIdentity id = NodeIdentity::from_node_number32(*n32, *n64);
    if (hasEd || hasX)
    {
        const auto edS =
            hasEd ? std::span<const std::uint8_t>{ed} : std::span<const std::uint8_t>{};
        const auto xS = hasX ? std::span<const std::uint8_t>{xk} : std::span<const std::uint8_t>{};
        if (const auto st = NodeIdentity::try_from_node_number_with_public_keys(
                NodeNumber32{*n32}, edS, xS, id, *n64, static_cast<KeyTrustState>(*trust));
            !st.is_ok())
        {
            return st;
        }
    }
    id.set_trust_state(static_cast<KeyTrustState>(*trust));
    out = NodeRecord{};
    out.identity = id;
    out.protocol = static_cast<MeshProtocolKind>(*proto);
    out.role = static_cast<NodeRole>(*role);
    out.hops_away = *hops;
    out.last_heard_utc = system::UtcTimestamp{static_cast<std::int64_t>(*heard)};
    out.last_rssi_dbm = static_cast<std::int16_t>(*rssi);
    out.last_snr_quarter_db = static_cast<std::int8_t>(*snr);
    out.is_favorite = (*fav == 1U);
    out.is_ignored = (*ign == 1U);
    return (out.short_name.assign(*sName) && out.long_name.assign(*lName))
               ? fnd::Status::ok()
               : fnd::Status{fnd::StatusCode::MalformedPayload};
}

fnd::Expected<std::size_t>
MeshNodeDirectory::SaveCheckpoint(std::span<std::uint8_t> destination,
                                  std::span<std::uint8_t> scratch) const noexcept
{
    if (scratch.size() < kMaxSerializedPayloadBytes)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    fnd::BinaryWriter writer{scratch};
    if (const auto st = writer.WriteU32(static_cast<std::uint32_t>(m_count)); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    for (std::size_t i = 0U; i < m_count; ++i)
    {
        if (const auto st = WriteRecord(writer, m_nodes[i]); !st.is_ok())
        {
            return fnd::unexpected(st);
        }
    }
    return fnd::CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion,
                                         writer.WrittenSpan(), destination);
}

fnd::Status MeshNodeDirectory::RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept
{
    const auto payload =
        fnd::CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchemaVersion, envelope);
    if (!payload.has_value())
    {
        return payload.error();
    }
    fnd::BinaryReader reader{*payload};
    const auto cnt = reader.ReadU32();
    if (!cnt.has_value() || *cnt > kCapacity)
    {
        return fnd::Status{fnd::StatusCode::MalformedPayload};
    }
    std::array<NodeRecord, kCapacity> staged{};
    for (std::uint32_t i = 0U; i < *cnt; ++i)
    {
        if (const auto st = ReadRecord(reader, staged[i]); !st.is_ok())
        {
            return st;
        }
    }
    if (!reader.IsAtEnd())
    {
        return fnd::Status{fnd::StatusCode::MalformedPayload};
    }
    m_nodes = staged;
    m_count = *cnt;
    return fnd::Status::ok();
}

} // namespace gbx::api::mesh_radio
