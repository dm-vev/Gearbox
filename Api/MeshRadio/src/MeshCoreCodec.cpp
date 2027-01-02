/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   MeshCoreCodec.cpp
 *
 * MeshCore v1 wire encoder/decoder and direct envelope helpers with strict
 * CRC-32 verification, path-hop bounds checking, and UTF-8 validation.
 */

#include "gbx/Api/MeshRadio/MeshCoreCodec.hpp"

#include <cstring>

#include "gbx/Api/MeshRadio/RadioRegion.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/Crc32.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::api::mesh_radio
{
namespace fnd = foundation;

namespace
{

[[nodiscard]] fnd::Status ParseHeader(std::uint8_t hdr, MeshCoreFrame& frame) noexcept
{
    const auto route = static_cast<std::uint8_t>(hdr & 0x03U);
    const auto type = static_cast<std::uint8_t>((hdr >> 2U) & 0x0FU);
    const auto version = static_cast<std::uint8_t>((hdr >> 6U) & 0x03U);
    if (!MeshCoreCodec::IsValidRouteType(route) || !MeshCoreCodec::IsValidPayloadType(type))
    {
        return fnd::Status{fnd::StatusCode::MalformedPayload};
    }
    if (version != MeshCoreCodec::kVersionV1)
    {
        return fnd::Status{fnd::StatusCode::SchemaVersionMismatch};
    }
    frame.routeType = static_cast<MeshCoreRouteType>(route);
    frame.payloadType = static_cast<MeshCorePayloadType>(type);
    frame.version = version;
    return fnd::Status::ok();
}

} // namespace

fnd::Status MeshCoreCodec::Validate(const MeshCoreFrame& frame) noexcept
{
    if (!IsValidRouteType(static_cast<std::uint8_t>(frame.routeType)) ||
        !IsValidPayloadType(static_cast<std::uint8_t>(frame.payloadType)))
    {
        return fnd::Status{fnd::StatusCode::InvalidArgument};
    }
    if (frame.version != kVersionV1)
    {
        return fnd::Status{fnd::StatusCode::SchemaVersionMismatch};
    }
    if (frame.pathLen > MeshCoreFrame::kMaxPathHops)
    {
        return fnd::Status{fnd::StatusCode::OutOfRange};
    }
    if (frame.payloadLen > MeshCoreFrame::kMaxPayloadBytes)
    {
        return make_mesh_radio_status(MeshRadioError::PayloadTooLarge);
    }
    return fnd::Status::ok();
}

fnd::Status MeshCoreCodec::AppendPathHop(MeshCoreFrame& frame, std::uint8_t hopHash) noexcept
{
    if (frame.pathLen >= MeshCoreFrame::kMaxPathHops)
    {
        return fnd::Status{fnd::StatusCode::QueueFull};
    }
    frame.pathHashes[frame.pathLen++] = hopHash;
    return fnd::Status::ok();
}

fnd::Expected<std::size_t> MeshCoreCodec::Encode(const MeshCoreFrame& frame,
                                                 std::span<std::uint8_t> destination) noexcept
{
    if (const auto st = Validate(frame); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    if (destination.size() < EncodedSize(frame))
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    fnd::BinaryWriter w{destination};
    const bool ok =
        w.WriteU8(PackHeader(frame.routeType, frame.payloadType, frame.version)).is_ok() &&
        (!HasTransportCode(frame.routeType) || w.WriteU32(frame.transportCode).is_ok()) &&
        w.WriteU8(frame.pathLen).is_ok() && w.WriteBytes(frame.PathSpan()).is_ok() &&
        w.WriteU8(frame.payloadLen).is_ok() && w.WriteBytes(frame.PayloadSpan()).is_ok();
    if (!ok)
    {
        return fnd::unexpected(w.GetStatus());
    }
    if (const auto st = w.WriteU32(fnd::Crc32::Compute(w.WrittenSpan())); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    return w.BytesWritten();
}

fnd::Expected<MeshCoreFrame> MeshCoreCodec::Decode(std::span<const std::uint8_t> wire) noexcept
{
    if (wire.size() < kMinFrameBytes || wire.size() > kMaxFrameBytes)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    // Verify CRC-32 before parsing header fields so corrupted frames fail fast.
    const std::size_t bodyLen = wire.size() - kTrailerCrcBytes;
    const auto crcRes = fnd::BinaryReader{wire.subspan(bodyLen, kTrailerCrcBytes)}.ReadU32();
    if (!crcRes.has_value() || *crcRes != fnd::Crc32::Compute(wire.subspan(0U, bodyLen)))
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::IntegrityCheckFailed});
    }
    fnd::BinaryReader r{wire.subspan(0U, bodyLen)};
    const auto hdr = r.ReadU8();
    MeshCoreFrame frame{};
    if (!hdr.has_value())
    {
        return fnd::unexpected(hdr.error());
    }
    if (const auto st = ParseHeader(*hdr, frame); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    if (HasTransportCode(frame.routeType))
    {
        const auto tc = r.ReadU32();
        if (!tc.has_value())
        {
            return fnd::unexpected(tc.error());
        }
        frame.transportCode = *tc;
    }
    const auto pathLen = r.ReadU8();
    if (!pathLen.has_value() || *pathLen > MeshCoreFrame::kMaxPathHops)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    frame.pathLen = *pathLen;
    if (!r.ReadBytes(std::span<std::uint8_t>{frame.pathHashes.data(), frame.pathLen}).is_ok())
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    const auto payLen = r.ReadU8();
    if (!payLen.has_value() || *payLen > MeshCoreFrame::kMaxPayloadBytes)
    {
        return fnd::unexpected(make_mesh_radio_status(MeshRadioError::PayloadTooLarge));
    }
    frame.payloadLen = *payLen;
    if (!r.ReadBytes(std::span<std::uint8_t>{frame.payload.data(), frame.payloadLen}).is_ok() ||
        !r.IsAtEnd())
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    return frame;
}

fnd::Status MeshCoreCodec::EncodeDirectEnvelope(const MeshCoreDirectEnvelope& env,
                                                MeshCoreFrame& outFrame) noexcept
{
    if (env.textLen > MeshCoreDirectEnvelope::kMaxTextBytes)
    {
        return make_mesh_radio_status(MeshRadioError::PayloadTooLarge);
    }
    if (!IsValidUtf8(env.TextView()))
    {
        return fnd::Status{fnd::StatusCode::MalformedPayload};
    }
    fnd::BinaryWriter w{std::span<std::uint8_t>{outFrame.payload.data(), outFrame.payload.size()}};
    const bool ok =
        w.WriteU32(env.senderNode32).is_ok() && w.WriteU32(env.recipientNode32).is_ok() &&
        w.WriteU32(env.packetId).is_ok() && w.WriteU8(env.flags).is_ok() &&
        (env.textLen == 0U ||
         w.WriteBytes(std::span<const std::uint8_t>{
                          reinterpret_cast<const std::uint8_t*>(env.text.data()), env.textLen})
             .is_ok());
    if (!ok)
    {
        return w.GetStatus();
    }
    outFrame.routeType = MeshCoreRouteType::Direct;
    outFrame.payloadType =
        env.IsAck() ? MeshCorePayloadType::Ack : MeshCorePayloadType::TextMessage;
    outFrame.version = kVersionV1;
    outFrame.payloadLen = static_cast<std::uint8_t>(w.BytesWritten());
    return fnd::Status::ok();
}

fnd::Expected<MeshCoreDirectEnvelope>
MeshCoreCodec::DecodeDirectEnvelope(const MeshCoreFrame& frame) noexcept
{
    if (frame.payloadType != MeshCorePayloadType::TextMessage &&
        frame.payloadType != MeshCorePayloadType::Ack)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    if (frame.payloadLen < MeshCoreDirectEnvelope::kHeaderBytes ||
        frame.payloadLen > frame.payload.size())
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    fnd::BinaryReader r{frame.PayloadSpan()};
    const auto s = r.ReadU32();
    const auto d = r.ReadU32();
    const auto id = r.ReadU32();
    const auto fl = r.ReadU8();
    if (!s || !d || !id || !fl)
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    const std::size_t rem = r.RemainingBytes();
    if (rem > MeshCoreDirectEnvelope::kMaxTextBytes)
    {
        return fnd::unexpected(make_mesh_radio_status(MeshRadioError::PayloadTooLarge));
    }
    MeshCoreDirectEnvelope env{*s, *d, *id, *fl, static_cast<std::uint8_t>(rem), {}};
    if (env.IsAck() != (frame.payloadType == MeshCorePayloadType::Ack) ||
        (env.flags &
         ~(MeshCoreDirectEnvelope::kFlagIsAck | MeshCoreDirectEnvelope::kFlagWantAck)) ||
        (env.IsAck() ? (rem != 0 || env.WantAck()) : rem == 0))
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    if (rem > 0U)
    {
        const auto slice = r.SliceBytes(rem);
        if (!slice.has_value())
        {
            return fnd::unexpected(slice.error());
        }
        std::memcpy(env.text.data(), slice->data(), rem);
    }
    if (!IsValidUtf8(env.TextView()))
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::MalformedPayload});
    }
    return env;
}

fnd::Expected<std::size_t>
MeshCoreCodec::EncodeDirectWire(std::uint32_t sender, std::uint32_t recipient,
                                std::uint32_t packetId, std::string_view utf8Text, bool wantAck,
                                bool isAck, std::span<std::uint8_t> destination) noexcept
{
    if (utf8Text.size() > MeshCoreDirectEnvelope::kMaxTextBytes)
    {
        return fnd::unexpected(make_mesh_radio_status(MeshRadioError::PayloadTooLarge));
    }
    MeshCoreDirectEnvelope env{};
    env.senderNode32 = sender;
    env.recipientNode32 = recipient;
    env.packetId = packetId;
    env.flags = static_cast<std::uint8_t>((wantAck ? MeshCoreDirectEnvelope::kFlagWantAck : 0U) |
                                          (isAck ? MeshCoreDirectEnvelope::kFlagIsAck : 0U));
    env.textLen = static_cast<std::uint8_t>(utf8Text.size());
    if (env.textLen > 0U)
    {
        std::memcpy(env.text.data(), utf8Text.data(), env.textLen);
    }
    MeshCoreFrame frame{};
    if (const auto st = EncodeDirectEnvelope(env, frame); !st.is_ok())
    {
        return fnd::unexpected(st);
    }
    return Encode(frame, destination);
}

fnd::Expected<MeshCoreDirectEnvelope>
MeshCoreCodec::DecodeDirectWire(std::span<const std::uint8_t> wireBytes,
                                std::uint8_t& outHops) noexcept
{
    const auto frame = Decode(wireBytes);
    if (!frame.has_value())
    {
        return fnd::unexpected(frame.error());
    }
    outHops = frame->pathLen;
    return DecodeDirectEnvelope(*frame);
}

bool MeshCoreCodec::IsValidUtf8(std::string_view text) noexcept
{
    for (std::size_t pos = 0U; pos < text.size();)
    {
        const auto d = fnd::utf8::decode_one(text.substr(pos));
        if (!d.valid || d.byte_length == 0U)
        {
            return false;
        }
        pos += d.byte_length;
    }
    return true;
}

} // namespace gbx::api::mesh_radio
