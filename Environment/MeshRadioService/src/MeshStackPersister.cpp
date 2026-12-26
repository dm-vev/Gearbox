/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   MeshStackPersister.cpp
 *
 * Binary serialization and CheckpointEnvelope verification for MeshDaemon
 * protocol state and opaque MeshCore/Meshtastic blobs. Zero heap.
 */
#include "gbx/Environment/MeshRadioService/MeshStackPersister.hpp"

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"

namespace gbx::environment::mesh_radio_service
{

foundation::Status MeshStackPersister::ValidateSnapshot(const MeshStackSnapshot& snapshot) noexcept
{
    if (static_cast<std::uint8_t>(snapshot.activeProtocol) >
        static_cast<std::uint8_t>(api::mesh_radio::MeshProtocolKind::Meshtastic))
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    if (static_cast<std::uint8_t>(snapshot.activeRegion) >
        static_cast<std::uint8_t>(api::mesh_radio::RadioRegionCode::Eu868Srd1Percent))
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    if (static_cast<std::uint8_t>(snapshot.activePreset) >
        static_cast<std::uint8_t>(api::mesh_radio::ModemPresetKind::MeshCoreUsStandard))
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    if (snapshot.meshCoreBlobLen > MeshStackSnapshot::kMaxStackBlobBytes ||
        snapshot.meshtasticBlobLen > MeshStackSnapshot::kMaxStackBlobBytes)
    {
        return foundation::Status{foundation::StatusCode::OutOfRange};
    }
    return foundation::Status::ok();
}

foundation::Status MeshStackPersister::EncodeProtoBlob(std::uint32_t localNodeNum,
                                                       std::uint64_t dedupTtlMs,
                                                       std::uint64_t duplicatesDropped,
                                                       std::span<std::uint8_t> dst,
                                                       std::uint16_t& outLen) noexcept
{
    foundation::BinaryWriter writer{dst};
    if (!writer.WriteU32(localNodeNum).is_ok() || !writer.WriteU64(dedupTtlMs).is_ok() ||
        !writer.WriteU64(duplicatesDropped).is_ok())
    {
        return writer.GetStatus();
    }
    outLen = static_cast<std::uint16_t>(writer.BytesWritten());
    return foundation::Status::ok();
}

foundation::Status MeshStackPersister::WriteSnapshot(foundation::BinaryWriter& writer,
                                                     const MeshStackSnapshot& snap) noexcept
{
    const bool ok = writer.WriteU8(static_cast<std::uint8_t>(snap.activeProtocol)).is_ok() &&
                    writer.WriteU8(static_cast<std::uint8_t>(snap.activeRegion)).is_ok() &&
                    writer.WriteU8(static_cast<std::uint8_t>(snap.activePreset)).is_ok() &&
                    writer.WriteU8(static_cast<std::uint8_t>(snap.txPowerDbm)).is_ok() &&
                    writer.WriteU32(snap.centerFreqHz).is_ok() &&
                    writer.WriteU32(snap.nextPacketId).is_ok() &&
                    writer.WriteU32(snap.switchCount).is_ok() &&
                    writer.WriteU16(snap.meshCoreBlobLen).is_ok() &&
                    writer.WriteU16(snap.meshtasticBlobLen).is_ok() &&
                    writer.WriteBytes(snap.MeshCoreBlobSpan()).is_ok() &&
                    writer.WriteBytes(snap.MeshtasticBlobSpan()).is_ok();
    return ok ? foundation::Status::ok() : writer.GetStatus();
}

foundation::Status MeshStackPersister::ReadSnapshot(foundation::BinaryReader& reader,
                                                    MeshStackSnapshot& outSnap) noexcept
{
    const auto proto = reader.ReadU8();
    const auto region = reader.ReadU8();
    const auto preset = reader.ReadU8();
    const auto txPower = reader.ReadU8();
    const auto freq = reader.ReadU32();
    const auto nextId = reader.ReadU32();
    const auto switches = reader.ReadU32();
    const auto mcLen = reader.ReadU16();
    const auto mtLen = reader.ReadU16();
    if (!proto || !region || !preset || !txPower || !freq || !nextId || !switches || !mcLen ||
        !mtLen)
    {
        return foundation::Status{foundation::StatusCode::MalformedPayload};
    }

    // Decode into a staged snapshot so malformed data never mutates outSnap.
    MeshStackSnapshot staged{};
    staged.activeProtocol = static_cast<api::mesh_radio::MeshProtocolKind>(*proto);
    staged.activeRegion = static_cast<api::mesh_radio::RadioRegionCode>(*region);
    staged.activePreset = static_cast<api::mesh_radio::ModemPresetKind>(*preset);
    staged.txPowerDbm = static_cast<std::int8_t>(*txPower);
    staged.centerFreqHz = *freq;
    staged.nextPacketId = *nextId;
    staged.switchCount = *switches;
    staged.meshCoreBlobLen = *mcLen;
    staged.meshtasticBlobLen = *mtLen;

    if (const auto st = ValidateSnapshot(staged); !st.is_ok())
    {
        return st;
    }
    if (*mcLen > 0U &&
        !reader.ReadBytes(std::span<std::uint8_t>{staged.meshCoreBlob.data(), *mcLen}).is_ok())
    {
        return foundation::Status{foundation::StatusCode::MalformedPayload};
    }
    if (*mtLen > 0U &&
        !reader.ReadBytes(std::span<std::uint8_t>{staged.meshtasticBlob.data(), *mtLen}).is_ok())
    {
        return foundation::Status{foundation::StatusCode::MalformedPayload};
    }
    if (!reader.IsAtEnd())
    {
        return foundation::Status{foundation::StatusCode::MalformedPayload};
    }
    outSnap = staged;
    return foundation::Status::ok();
}

foundation::Expected<std::size_t>
MeshStackPersister::SaveState(const MeshStackSnapshot& snapshot,
                              std::span<std::uint8_t> destination,
                              std::span<std::uint8_t> scratch) noexcept
{
    if (const auto st = ValidateSnapshot(snapshot); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (scratch.size() < kMaxSerializedPayloadBytes)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    foundation::BinaryWriter writer{scratch};
    if (const auto st = WriteSnapshot(writer, snapshot); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    return foundation::CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion,
                                                writer.WrittenSpan(), destination);
}

foundation::Status MeshStackPersister::LoadState(std::span<const std::uint8_t> envelopeBytes,
                                                 MeshStackSnapshot& outSnapshot) noexcept
{
    const auto payloadRes = foundation::CheckpointEnvelope::Verify(
        kCheckpointMagic, kCheckpointSchemaVersion, envelopeBytes);
    if (!payloadRes.has_value())
    {
        return payloadRes.error();
    }
    foundation::BinaryReader reader{*payloadRes};
    return ReadSnapshot(reader, outSnapshot);
}

foundation::Expected<std::size_t> MeshStackPersister::SaveWithBlobs(
    MeshStackSnapshot& snap, std::uint32_t localNodeNum, std::uint64_t mcTtlMs,
    std::uint64_t mcDrops, std::uint64_t mtTtlMs, std::uint64_t mtDrops,
    std::span<std::uint8_t> destination, std::span<std::uint8_t> scratch) noexcept
{
    const auto s1 =
        EncodeProtoBlob(localNodeNum, mcTtlMs, mcDrops, snap.meshCoreBlob, snap.meshCoreBlobLen);
    const auto s2 = EncodeProtoBlob(localNodeNum, mtTtlMs, mtDrops, snap.meshtasticBlob,
                                    snap.meshtasticBlobLen);
    if (!s1.is_ok() || !s2.is_ok())
    {
        return foundation::unexpected(s1.is_ok() ? s2 : s1);
    }
    return SaveState(snap, destination, scratch);
}

} // namespace gbx::environment::mesh_radio_service
