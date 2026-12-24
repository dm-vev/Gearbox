#include "gbx/Api/Companion/BridgeFrameCodec.hpp"

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::api::companion
{

foundation::Expected<std::size_t>
BridgeFrameCodec::Encode(BridgeMessageType msgType, std::uint32_t seqId,
                         std::span<const std::uint8_t> payload,
                         std::span<std::uint8_t> destination) noexcept
{
    if (!IsValidMessageType(static_cast<std::uint16_t>(msgType)))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
#if SIZE_MAX > UINT32_MAX
    if (payload.size() > 0xFFFFFFFFULL)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MessageTooLarge});
    }
#endif
    if (payload.size() > kMaxPayloadBytes)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MessageTooLarge});
    }
    if (destination.size() < kMinFrameBytes ||
        payload.size() > (destination.size() - kMinFrameBytes))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }

    foundation::BinaryWriter writer{destination};
    if (const auto st = writer.WriteU32(kMagic); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = writer.WriteU16(kVersion); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = writer.WriteU16(static_cast<std::uint16_t>(msgType)); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = writer.WriteU32(seqId); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = writer.WriteU32(static_cast<std::uint32_t>(payload.size())); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    if (const auto st = writer.WriteBytes(payload); !st.is_ok())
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

foundation::Expected<BridgeFrame>
BridgeFrameCodec::Decode(std::span<const std::uint8_t> wireBytes) noexcept
{
    if (wireBytes.size() < kMinFrameBytes)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }

    foundation::BinaryReader reader{wireBytes};
    const auto magic = reader.ReadU32();
    const auto version = reader.ReadU16();
    const auto rawType = reader.ReadU16();
    const auto seqId = reader.ReadU32();
    const auto payloadLen = reader.ReadU32();
    if (!magic.has_value() || !version.has_value() || !rawType.has_value() || !seqId.has_value() ||
        !payloadLen.has_value())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    if (magic.value() != kMagic)
    {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::InvalidPackageMagic});
    }
    if (version.value() != kVersion)
    {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::SchemaVersionMismatch});
    }
    if (!IsValidMessageType(rawType.value()))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    if (payloadLen.value() > kMaxPayloadBytes)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MessageTooLarge});
    }

    const auto payload = reader.SliceBytes(payloadLen.value());
    const auto wireCrc = reader.ReadU32();
    if (!payload.has_value() || !wireCrc.has_value() || !reader.IsAtEnd())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    const std::span<const std::uint8_t> covered = wireBytes.subspan(0U, wireBytes.size() - 4U);
    if (foundation::Crc32::Compute(covered) != wireCrc.value())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::ChecksumMismatch});
    }

    BridgeFrame frame{};
    frame.msgType = static_cast<BridgeMessageType>(rawType.value());
    frame.seqId = seqId.value();
    frame.payload = payload.value();
    return frame;
}

} // namespace gbx::api::companion
