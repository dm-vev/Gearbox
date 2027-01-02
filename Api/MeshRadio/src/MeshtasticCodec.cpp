/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiMeshRadio
 * File:   MeshtasticCodec.cpp
 *
 * Meshtastic LoRa packet encoder/decoder and port payload helpers with
 * FIFO-size bounds checks, CRC-32 validation, and optional UTF-8 checking.
 */

#include "gbx/Api/MeshRadio/MeshtasticCodec.hpp"

#include <cstring>
#include <string_view>

#include "gbx/Api/MeshRadio/RadioRegion.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/Crc32.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::api::mesh_radio
{

namespace
{

[[nodiscard]] bool IsValidUtf8Bytes(std::span<const std::uint8_t> bytes) noexcept
{
    const std::string_view text{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        const auto decoded = foundation::utf8::decode_one(text.substr(pos));
        if (!decoded.valid || decoded.byte_length == 0U)
        {
            return false;
        }
        pos += decoded.byte_length;
    }
    return true;
}

} // namespace

foundation::Status MeshtasticCodec::Validate(const MeshtasticPacket& packet) noexcept
{
    if (packet.flags.hopLimit > kMaxHopField || packet.flags.hopStart > kMaxHopField)
    {
        return foundation::Status{foundation::StatusCode::OutOfRange};
    }
    if (packet.payloadLen > kMaxPayloadBytes)
    {
        return make_mesh_radio_status(MeshRadioError::PayloadTooLarge);
    }
    if (EncodedSize(packet.payloadLen) > kMaxLoraFifoBytes)
    {
        return make_mesh_radio_status(MeshRadioError::PayloadTooLarge);
    }
    return foundation::Status::ok();
}

foundation::Expected<std::size_t>
MeshtasticCodec::Encode(const MeshtasticPacket& packet,
                        std::span<std::uint8_t> destination) noexcept
{
    const foundation::Status validSt = Validate(packet);
    if (!validSt.is_ok())
    {
        return foundation::unexpected(validSt);
    }
    const std::size_t totalBytes = EncodedSize(packet.payloadLen);
    if (destination.size() < totalBytes)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }

    foundation::BinaryWriter writer{destination};
    if (const auto st = writer.WriteU32(packet.toNode); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = writer.WriteU32(packet.fromNode); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = writer.WriteU32(packet.packetId); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = writer.WriteU8(PackFlags(packet.flags)); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = writer.WriteU8(packet.channelHash); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = writer.WriteU8(packet.nextHop); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = writer.WriteU8(packet.relayNode); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = writer.WriteBytes(packet.PayloadSpan()); !st.is_ok())
    {
        return foundation::unexpected(st);
    }

    const std::uint32_t crc = foundation::Crc32::Compute(writer.WrittenSpan());
    if (const auto st = writer.WriteU32(crc); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    return writer.BytesWritten();
}

foundation::Expected<MeshtasticPacket>
MeshtasticCodec::Decode(std::span<const std::uint8_t> wireBytes) noexcept
{
    if (wireBytes.size() < kMinFrameBytes || wireBytes.size() > kMaxLoraFifoBytes)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    const std::size_t bodyLen = wireBytes.size() - kTrailerCrcBytes;
    const std::size_t payloadLen = bodyLen - kHeaderBytes;
    if (payloadLen > kMaxPayloadBytes)
    {
        return foundation::unexpected(make_mesh_radio_status(MeshRadioError::PayloadTooLarge));
    }

    // Verify trailing CRC-32 before reading packet header fields.
    const std::uint32_t computedCrc = foundation::Crc32::Compute(wireBytes.subspan(0U, bodyLen));
    foundation::BinaryReader crcReader{wireBytes.subspan(bodyLen, kTrailerCrcBytes)};
    const auto wireCrc = crcReader.ReadU32();
    if (!wireCrc.has_value() || wireCrc.value() != computedCrc)
    {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::IntegrityCheckFailed});
    }

    foundation::BinaryReader reader{wireBytes.subspan(0U, bodyLen)};
    MeshtasticPacket pkt{};
    const auto toNode = reader.ReadU32();
    const auto fromNode = reader.ReadU32();
    const auto pktId = reader.ReadU32();
    const auto packedFlags = reader.ReadU8();
    const auto channel = reader.ReadU8();
    const auto nextHop = reader.ReadU8();
    const auto relayNode = reader.ReadU8();
    if (!toNode.has_value() || !fromNode.has_value() || !pktId.has_value() ||
        !packedFlags.has_value() || !channel.has_value() || !nextHop.has_value() ||
        !relayNode.has_value())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    pkt.toNode = toNode.value();
    pkt.fromNode = fromNode.value();
    pkt.packetId = pktId.value();
    pkt.flags = UnpackFlags(packedFlags.value());
    pkt.channelHash = channel.value();
    pkt.nextHop = nextHop.value();
    pkt.relayNode = relayNode.value();
    pkt.payloadLen = static_cast<std::uint8_t>(payloadLen);
    if (payloadLen > 0U)
    {
        if (const auto st =
                reader.ReadBytes(std::span<std::uint8_t>{pkt.payload.data(), payloadLen});
            !st.is_ok())
        {
            return foundation::unexpected(st);
        }
    }
    return pkt;
}

foundation::Status MeshtasticCodec::SetPortPayload(MeshtasticPacket& packet, std::uint8_t portNum,
                                                   std::span<const std::uint8_t> body,
                                                   bool validateUtf8) noexcept
{
    if (body.size() + 2U > kMaxPayloadBytes)
    {
        return make_mesh_radio_status(MeshRadioError::PayloadTooLarge);
    }
    if (validateUtf8 && !IsValidUtf8Bytes(body))
    {
        return foundation::Status{foundation::StatusCode::MalformedPayload};
    }
    packet.payload[0U] = portNum;
    packet.payload[1U] = static_cast<std::uint8_t>(body.size());
    if (!body.empty())
    {
        std::memcpy(packet.payload.data() + 2U, body.data(), body.size());
    }
    packet.payloadLen = static_cast<std::uint8_t>(body.size() + 2U);
    return foundation::Status::ok();
}

foundation::Expected<std::span<const std::uint8_t>>
MeshtasticCodec::ExtractPortPayload(const MeshtasticPacket& packet,
                                    std::uint8_t& outPortNum) noexcept
{
    if (packet.payloadLen < 2U || packet.payloadLen > packet.payload.size())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    const std::size_t bodyLen = packet.payload[1U];
    if (bodyLen + 2U != packet.payloadLen)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    outPortNum = packet.payload[0U];
    const auto body = std::span<const std::uint8_t>{packet.payload.data() + 2U, bodyLen};
    if ((outPortNum == kPortTextMessage && (body.empty() || !IsValidUtf8Bytes(body))) ||
        (outPortNum == kPortRoutingAck && !body.empty()))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    return body;
}

foundation::Expected<std::size_t>
MeshtasticCodec::EncodePortWire(std::uint32_t fromNode, std::uint32_t toNode,
                                std::uint32_t packetId, std::uint8_t hopLimit, bool wantAck,
                                std::uint8_t portNum, std::span<const std::uint8_t> body,
                                bool validateUtf8, std::span<std::uint8_t> destination) noexcept
{
    MeshtasticPacket pkt{};
    pkt.toNode = toNode;
    pkt.fromNode = fromNode;
    pkt.packetId = packetId;
    pkt.flags = MeshtasticFlags{hopLimit, wantAck, false, hopLimit};
    if (const auto st = SetPortPayload(pkt, portNum, body, validateUtf8); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    return Encode(pkt, destination);
}

foundation::Expected<std::span<const std::uint8_t>>
MeshtasticCodec::DecodePortWire(std::span<const std::uint8_t> wireBytes,
                                MeshtasticPacket& outPacket, std::uint8_t& outPortNum,
                                std::uint8_t& outHops) noexcept
{
    const auto decoded = Decode(wireBytes);
    if (!decoded.has_value())
    {
        return foundation::unexpected(decoded.error());
    }
    outPacket = *decoded;
    outHops = (outPacket.flags.hopStart >= outPacket.flags.hopLimit)
                  ? static_cast<std::uint8_t>(outPacket.flags.hopStart - outPacket.flags.hopLimit)
                  : 0U;
    return ExtractPortPayload(outPacket, outPortNum);
}

} // namespace gbx::api::mesh_radio
