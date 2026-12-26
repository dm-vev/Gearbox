/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Libraries (Foundation)
 * Module: GbxFoundation
 * File:   CheckpointEnvelope.cpp
 *
 * Implementation of 16-byte magic/version/length/CRC-32 envelope sealing and
 * strict verification for suspend/resume state snapshots.
 */

#include "gbx/Foundation/CheckpointEnvelope.hpp"

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::foundation
{

Expected<std::size_t> CheckpointEnvelope::Seal(std::uint32_t magic, std::uint32_t schemaVersion,
                                               std::span<const std::uint8_t> payload,
                                               std::span<std::uint8_t> destination) noexcept
{
#if SIZE_MAX > UINT32_MAX
    if (payload.size() > 0xFFFFFFFFULL)
    {
        return unexpected(Status{StatusCode::OutOfRange});
    }
#endif
    if (destination.size() < CheckpointHeader::kEncodedBytes ||
        payload.size() > (destination.size() - CheckpointHeader::kEncodedBytes))
    {
        return unexpected(Status{StatusCode::BufferTooSmall});
    }

    const std::uint32_t crc = Crc32::Compute(payload);
    BinaryWriter writer{destination};
    if (const Status st = writer.WriteU32(magic); !st.is_ok())
    {
        return unexpected(st);
    }
    if (const Status st = writer.WriteU32(schemaVersion); !st.is_ok())
    {
        return unexpected(st);
    }
    if (const Status st = writer.WriteU32(static_cast<std::uint32_t>(payload.size())); !st.is_ok())
    {
        return unexpected(st);
    }
    if (const Status st = writer.WriteU32(crc); !st.is_ok())
    {
        return unexpected(st);
    }
    if (const Status st = writer.WriteBytes(payload); !st.is_ok())
    {
        return unexpected(st);
    }
    return writer.BytesWritten();
}

Expected<std::span<const std::uint8_t>>
CheckpointEnvelope::Verify(std::uint32_t expectedMagic, std::uint32_t expectedSchemaVersion,
                           std::span<const std::uint8_t> envelopeBytes,
                           CheckpointHeader* outHeader) noexcept
{
    BinaryReader reader{envelopeBytes};
    const auto magic = reader.ReadU32();
    const auto version = reader.ReadU32();
    const auto payloadBytes = reader.ReadU32();
    const auto payloadCrc = reader.ReadU32();
    if (!magic.has_value() || !version.has_value() || !payloadBytes.has_value() ||
        !payloadCrc.has_value())
    {
        return unexpected(Status{StatusCode::CheckpointCorrupt});
    }
    if (magic.value() != expectedMagic)
    {
        return unexpected(Status{StatusCode::InvalidPackageMagic});
    }
    if (version.value() != expectedSchemaVersion)
    {
        return unexpected(Status{StatusCode::CheckpointVersionMismatch});
    }
    const auto payload = reader.SliceBytes(payloadBytes.value());
    if (!payload.has_value() || !reader.IsAtEnd())
    {
        return unexpected(Status{StatusCode::CheckpointCorrupt});
    }
    if (Crc32::Compute(payload.value()) != payloadCrc.value())
    {
        return unexpected(Status{StatusCode::ChecksumMismatch});
    }
    if (outHeader != nullptr)
    {
        *outHeader = CheckpointHeader{magic.value(), version.value(), payloadBytes.value(),
                                      payloadCrc.value()};
    }
    return payload.value();
}

} // namespace gbx::foundation
