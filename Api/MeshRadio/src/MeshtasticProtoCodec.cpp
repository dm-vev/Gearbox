/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — API Kit (World1)
 * Module: GbxApiMeshRadio
 * File:   MeshtasticProtoCodec.cpp
 *
 * Zero-heap protobuf wire encoder and decoder for Meshtastic Data and Position payloads.
 */

#include "gbx/Api/MeshRadio/MeshtasticProtoCodec.hpp"

#include <cstring>
#include <limits>

#include "gbx/Foundation/ByteOrder.hpp"

namespace gbx::api::mesh_radio
{
namespace
{

constexpr std::uint8_t kWireVarint = 0U;
constexpr std::uint8_t kWireFixed64 = 1U;
constexpr std::uint8_t kWireBytes = 2U;
constexpr std::uint8_t kWireFixed32 = 5U;

[[nodiscard]] bool WriteVarint(std::span<std::uint8_t> dst, std::size_t& off,
                               std::uint64_t val) noexcept
{
    do
    {
        if (off >= dst.size())
        {
            return false;
        }
        std::uint8_t byte = static_cast<std::uint8_t>(val & 0x7FU);
        val >>= 7U;
        if (val != 0ULL)
        {
            byte |= 0x80U;
        }
        dst[off++] = byte;
    } while (val != 0ULL);
    return true;
}

[[nodiscard]] bool WriteVarintField(std::span<std::uint8_t> dst, std::size_t& off,
                                    std::uint32_t field, std::uint64_t val) noexcept
{
    return WriteVarint(dst, off, (static_cast<std::uint64_t>(field) << 3U) | kWireVarint) &&
           WriteVarint(dst, off, val);
}

[[nodiscard]] bool WriteFixed32Field(std::span<std::uint8_t> dst, std::size_t& off,
                                     std::uint32_t field, std::uint32_t val) noexcept
{
    if (!WriteVarint(dst, off, (static_cast<std::uint64_t>(field) << 3U) | kWireFixed32) ||
        (off + 4U) > dst.size())
    {
        return false;
    }
    foundation::write_little_endian_u32(dst.data() + off, val);
    off += 4U;
    return true;
}

[[nodiscard]] bool ReadVarint(std::span<const std::uint8_t> src, std::size_t& off,
                              std::uint64_t& outVal) noexcept
{
    outVal = 0ULL;
    for (std::uint32_t shift = 0U; off < src.size() && shift < 64U; shift += 7U)
    {
        const std::uint8_t b = src[off++];
        if (shift == 63U && b > 0x01U)
        {
            return false;
        }
        outVal |= static_cast<std::uint64_t>(b & 0x7FU) << shift;
        if ((b & 0x80U) == 0U)
        {
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool DecodeFieldTag(std::span<const std::uint8_t> src, std::size_t& off,
                                  std::uint32_t& outField, std::uint8_t& outWire) noexcept
{
    std::uint64_t tag = 0ULL;
    if (!ReadVarint(src, off, tag))
    {
        return false;
    }
    const std::uint64_t rawField = tag >> 3U;
    if (rawField == 0ULL || rawField > std::numeric_limits<std::uint32_t>::max())
    {
        return false;
    }
    outField = static_cast<std::uint32_t>(rawField);
    outWire = static_cast<std::uint8_t>(tag & 0x07U);
    return true;
}

[[nodiscard]] foundation::Status MalformedStatus() noexcept
{
    return foundation::Status{foundation::StatusCode::MalformedPayload};
}

[[nodiscard]] bool ReadFixed32(std::span<const std::uint8_t> src, std::size_t& off,
                               std::uint32_t& outVal) noexcept
{
    if ((off + 4U) > src.size())
    {
        return false;
    }
    outVal = foundation::read_little_endian_u32(src.data() + off);
    off += 4U;
    return true;
}

[[nodiscard]] bool SkipUnknownField(std::span<const std::uint8_t> src, std::size_t& off,
                                    std::uint8_t wire) noexcept
{
    std::uint64_t v = 0ULL;
    if (wire == kWireVarint)
    {
        return ReadVarint(src, off, v);
    }
    if (wire == kWireFixed64 && (off + 8U) <= src.size())
    {
        off += 8U;
        return true;
    }
    if (wire == kWireFixed32 && (off + 4U) <= src.size())
    {
        off += 4U;
        return true;
    }
    if (wire == kWireBytes && ReadVarint(src, off, v) && v <= (src.size() - off))
    {
        off += static_cast<std::size_t>(v);
        return true;
    }
    return false;
}

} // namespace

foundation::Expected<std::size_t>
MeshtasticProtoCodec::EncodeData(const MeshtasticDataProto& msg,
                                 std::span<std::uint8_t> destination) noexcept
{
    if (msg.payloadLen > MeshtasticDataProto::kMaxPayloadBytes)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MessageTooLarge});
    }
    std::size_t off = 0U;
    bool ok = true;
    if (msg.portNum != MeshtasticPortNum::UnknownApp)
    {
        ok = ok && WriteVarintField(destination, off, 1U, static_cast<std::uint64_t>(msg.portNum));
    }
    if (ok && msg.payloadLen > 0U)
    {
        ok = WriteVarint(destination, off, (2ULL << 3U) | kWireBytes) &&
             WriteVarint(destination, off, msg.payloadLen) &&
             (off + msg.payloadLen) <= destination.size();
        if (ok)
        {
            std::memcpy(destination.data() + off, msg.payload.data(), msg.payloadLen);
            off += msg.payloadLen;
        }
    }
    if (ok && msg.wantResponse)
    {
        ok = WriteVarintField(destination, off, 3U, 1ULL);
    }
    if (ok && msg.dest != 0U)
    {
        ok = WriteFixed32Field(destination, off, 4U, msg.dest);
    }
    if (ok && msg.source != 0U)
    {
        ok = WriteFixed32Field(destination, off, 5U, msg.source);
    }
    if (ok && msg.requestId != 0U)
    {
        ok = WriteFixed32Field(destination, off, 6U, msg.requestId);
    }
    return ok ? foundation::Expected<std::size_t>{off}
              : foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
}

foundation::Expected<MeshtasticDataProto>
MeshtasticProtoCodec::DecodeData(std::span<const std::uint8_t> wireBytes) noexcept
{
    MeshtasticDataProto out{};
    std::size_t off = 0U;
    while (off < wireBytes.size())
    {
        std::uint32_t field = 0U;
        std::uint8_t wire = 0U;
        if (!DecodeFieldTag(wireBytes, off, field, wire))
        {
            return foundation::unexpected(MalformedStatus());
        }
        std::uint64_t uv = 0ULL;
        std::uint32_t fv = 0U;
        if (field == 1U && wire == kWireVarint)
        {
            if (!ReadVarint(wireBytes, off, uv))
            {
                return foundation::unexpected(MalformedStatus());
            }
            out.portNum = static_cast<MeshtasticPortNum>(uv);
        }
        else if (field == 2U && wire == kWireBytes)
        {
            if (!ReadVarint(wireBytes, off, uv) || uv > MeshtasticDataProto::kMaxPayloadBytes ||
                uv > (wireBytes.size() - off))
            {
                return foundation::unexpected(MalformedStatus());
            }
            out.payloadLen = static_cast<std::uint8_t>(uv);
            if (uv > 0U)
            {
                std::memcpy(out.payload.data(), wireBytes.data() + off,
                            static_cast<std::size_t>(uv));
                off += static_cast<std::size_t>(uv);
            }
        }
        else if (field == 3U && wire == kWireVarint)
        {
            if (!ReadVarint(wireBytes, off, uv))
            {
                return foundation::unexpected(MalformedStatus());
            }
            out.wantResponse = (uv != 0ULL);
        }
        else if ((field == 4U || field == 5U || field == 6U) && wire == kWireFixed32)
        {
            if (!ReadFixed32(wireBytes, off, fv))
            {
                return foundation::unexpected(MalformedStatus());
            }
            (field == 4U ? out.dest : (field == 5U ? out.source : out.requestId)) = fv;
        }
        else if (!SkipUnknownField(wireBytes, off, wire))
        {
            return foundation::unexpected(MalformedStatus());
        }
    }
    return out;
}

foundation::Expected<std::size_t>
MeshtasticProtoCodec::EncodePosition(const MeshtasticPositionProto& pos,
                                     std::span<std::uint8_t> destination) noexcept
{
    std::size_t off = 0U;
    bool ok = true;
    if (pos.latitudeI != 0)
    {
        ok = ok &&
             WriteFixed32Field(destination, off, 1U, static_cast<std::uint32_t>(pos.latitudeI));
    }
    if (ok && pos.longitudeI != 0)
    {
        ok = WriteFixed32Field(destination, off, 2U, static_cast<std::uint32_t>(pos.longitudeI));
    }
    if (ok && pos.altitudeMeters != 0)
    {
        ok = WriteVarintField(
            destination, off, 3U,
            static_cast<std::uint64_t>(static_cast<std::int64_t>(pos.altitudeMeters)));
    }
    if (ok && pos.timeEpochSec != 0U)
    {
        ok = WriteFixed32Field(destination, off, 4U, pos.timeEpochSec);
    }
    if (ok && pos.satsInView != 0U)
    {
        ok = WriteVarintField(destination, off, 19U, pos.satsInView);
    }
    return ok ? foundation::Expected<std::size_t>{off}
              : foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
}

foundation::Expected<MeshtasticPositionProto>
MeshtasticProtoCodec::DecodePosition(std::span<const std::uint8_t> wireBytes) noexcept
{
    MeshtasticPositionProto out{};
    std::size_t off = 0U;
    while (off < wireBytes.size())
    {
        std::uint32_t field = 0U;
        std::uint8_t wire = 0U;
        if (!DecodeFieldTag(wireBytes, off, field, wire))
        {
            return foundation::unexpected(MalformedStatus());
        }
        std::uint64_t uv = 0ULL;
        std::uint32_t fv = 0U;
        if ((field == 1U || field == 2U || field == 4U) && wire == kWireFixed32)
        {
            if (!ReadFixed32(wireBytes, off, fv))
            {
                return foundation::unexpected(MalformedStatus());
            }
            if (field == 1U)
            {
                out.latitudeI = static_cast<std::int32_t>(fv);
            }
            else if (field == 2U)
            {
                out.longitudeI = static_cast<std::int32_t>(fv);
            }
            else
            {
                out.timeEpochSec = fv;
            }
        }
        else if ((field == 3U || field == 19U) && wire == kWireVarint)
        {
            if (!ReadVarint(wireBytes, off, uv))
            {
                return foundation::unexpected(MalformedStatus());
            }
            if (field == 3U)
            {
                out.altitudeMeters = static_cast<std::int32_t>(uv);
            }
            else
            {
                out.satsInView = static_cast<std::uint32_t>(uv);
            }
        }
        else if (!SkipUnknownField(wireBytes, off, wire))
        {
            return foundation::unexpected(MalformedStatus());
        }
    }
    return out;
}

} // namespace gbx::api::mesh_radio
