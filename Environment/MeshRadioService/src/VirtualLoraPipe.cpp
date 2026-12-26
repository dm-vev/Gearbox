/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   VirtualLoraPipe.cpp
 *
 * In-memory LoRa RF delivery simulation with RF parameter matching, fault
 * injection, and CRC-32 framed "GBLP" UDP datagram codec. Zero heap.
 */
#include "gbx/Environment/MeshRadioService/VirtualLoraPipe.hpp"

#include <cstring>

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::environment::mesh_radio_service
{

foundation::Expected<std::uint8_t>
VirtualLoraPipe::RegisterEndpoint(const LoraRfParams& rf) noexcept
{
    for (std::size_t i = 0U; i < kMaxEndpoints; ++i)
    {
        if (!m_endpoints[i].active)
        {
            m_endpoints[i] = EndpointState{};
            m_endpoints[i].active = true;
            m_endpoints[i].rf = rf;
            return static_cast<std::uint8_t>(i);
        }
    }
    return foundation::unexpected(foundation::Status{foundation::StatusCode::QueueFull});
}

foundation::Status VirtualLoraPipe::UpdateEndpointRf(std::uint8_t endpointId,
                                                     const LoraRfParams& rf) noexcept
{
    if (endpointId >= kMaxEndpoints || !m_endpoints[endpointId].active)
    {
        return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    m_endpoints[endpointId].rf = rf;
    return foundation::Status::ok();
}

bool VirtualLoraPipe::ShouldDrop() noexcept
{
    if (m_faults.dropNext)
    {
        m_faults.dropNext = false;
        return true;
    }
    if (m_faults.dropEveryNth > 0U && (m_txCount % m_faults.dropEveryNth) == 0U)
    {
        return true;
    }
    return false;
}

bool VirtualLoraPipe::ShouldInjectCrcError() noexcept
{
    if (m_faults.crcErrorNext)
    {
        m_faults.crcErrorNext = false;
        return true;
    }
    if (m_faults.crcErrorEveryNth > 0U && (m_txCount % m_faults.crcErrorEveryNth) == 0U)
    {
        return true;
    }
    return false;
}

void VirtualLoraPipe::PushFrame(EndpointState& target, const PipeRxFrame& frame) noexcept
{
    if (target.count >= kEndpointQueueCapacity)
    {
        target.head = (target.head + 1U) % kEndpointQueueCapacity;
        --target.count;
    }
    const std::size_t tail = (target.head + target.count) % kEndpointQueueCapacity;
    target.queue[tail] = frame;
    ++target.count;
}

foundation::Status VirtualLoraPipe::Transmit(std::uint8_t senderEndpointId, const LoraRfParams& rf,
                                             std::span<const std::uint8_t> bytes,
                                             std::int16_t rssiDbm,
                                             std::int8_t snrQuarterDb) noexcept
{
    if (senderEndpointId >= kMaxEndpoints || !m_endpoints[senderEndpointId].active)
    {
        return foundation::Status{foundation::StatusCode::InvalidHandle};
    }
    if (bytes.empty() || bytes.size() > PipeRxFrame::kMaxFrameBytes)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }

    ++m_txCount;
    if (ShouldDrop())
    {
        ++m_droppedCount;
        return foundation::Status::ok();
    }

    PipeRxFrame frame{};
    frame.rf = rf;
    frame.rssiDbm = rssiDbm;
    frame.snrQuarterDb = snrQuarterDb;
    frame.frameLen = static_cast<std::uint16_t>(bytes.size());
    std::memcpy(frame.data.data(), bytes.data(), bytes.size());

    // Flip one bit in the final payload byte to simulate an RF CRC mismatch.
    if (ShouldInjectCrcError())
    {
        frame.crcError = true;
        frame.data[frame.frameLen - 1U] ^= 0x01U;
        ++m_crcInjectedCount;
    }

    for (std::size_t i = 0U; i < kMaxEndpoints; ++i)
    {
        if (i == senderEndpointId || !m_endpoints[i].active)
        {
            continue;
        }
        if (!m_endpoints[i].rf.Matches(rf))
        {
            ++m_mismatchedSkipped;
            continue;
        }
        PushFrame(m_endpoints[i], frame);
    }
    return foundation::Status::ok();
}

foundation::Expected<bool> VirtualLoraPipe::Receive(std::uint8_t endpointId,
                                                    PipeRxFrame& outFrame) noexcept
{
    if (endpointId >= kMaxEndpoints || !m_endpoints[endpointId].active)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidHandle});
    }
    EndpointState& ep = m_endpoints[endpointId];
    if (ep.count == 0U)
    {
        return false;
    }
    outFrame = ep.queue[ep.head];
    ep.head = (ep.head + 1U) % kEndpointQueueCapacity;
    --ep.count;
    return true;
}

bool VirtualLoraPipe::IsChannelBusy(std::uint8_t endpointId) const noexcept
{
    if (endpointId >= kMaxEndpoints || !m_endpoints[endpointId].active)
    {
        return false;
    }
    return m_faults.forceChannelBusy;
}

void VirtualLoraPipe::SetFaultConfig(const PipeFaultConfig& config) noexcept
{
    m_faults = config;
}

void VirtualLoraPipe::Reset() noexcept
{
    m_endpoints.fill(EndpointState{});
    m_faults = PipeFaultConfig{};
    m_txCount = 0ULL;
    m_droppedCount = 0ULL;
    m_crcInjectedCount = 0ULL;
    m_mismatchedSkipped = 0ULL;
}

foundation::Expected<std::size_t>
VirtualLoraPipe::EncodeUdpDatagram(const LoraRfParams& rf, std::span<const std::uint8_t> frameBytes,
                                   std::int16_t rssiDbm, std::int8_t snrQuarterDb, bool crcError,
                                   std::span<std::uint8_t> destination) noexcept
{
    if (frameBytes.empty() || frameBytes.size() > PipeRxFrame::kMaxFrameBytes)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::size_t totalBytes = kUdpHeaderBytes + frameBytes.size() + kUdpTrailerBytes;
    if (destination.size() < totalBytes)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }

    foundation::BinaryWriter writer{destination};
    const std::uint16_t flags = crcError ? 0x0001U : 0x0000U;
    if (!writer.WriteU32(kUdpMagic).is_ok() || !writer.WriteU16(kUdpVersion).is_ok() ||
        !writer.WriteU16(flags).is_ok() || !writer.WriteU32(rf.centerFreqHz).is_ok() ||
        !writer.WriteU32(rf.bandwidthHz).is_ok() || !writer.WriteU8(rf.spreadingFactor).is_ok() ||
        !writer.WriteU8(0U).is_ok() || !writer.WriteU16(rf.syncWord).is_ok() ||
        !writer.WriteU16(static_cast<std::uint16_t>(rssiDbm)).is_ok() ||
        !writer.WriteU8(static_cast<std::uint8_t>(snrQuarterDb)).is_ok() ||
        !writer.WriteU8(static_cast<std::uint8_t>(frameBytes.size())).is_ok() ||
        !writer.WriteBytes(frameBytes).is_ok())
    {
        return foundation::unexpected(writer.GetStatus());
    }
    const std::uint32_t crc = foundation::Crc32::Compute(writer.WrittenSpan());
    if (const auto st = writer.WriteU32(crc); !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    return writer.BytesWritten();
}

foundation::Expected<PipeRxFrame>
VirtualLoraPipe::DecodeUdpDatagram(std::span<const std::uint8_t> datagram) noexcept
{
    if (datagram.size() < kUdpHeaderBytes + 1U + kUdpTrailerBytes ||
        datagram.size() > kMaxUdpDatagramBytes)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    // Verify CRC-32 over header + payload before trusting any wire length fields.
    const std::size_t bodyLen = datagram.size() - kUdpTrailerBytes;
    const std::uint32_t computedCrc = foundation::Crc32::Compute(datagram.subspan(0U, bodyLen));
    foundation::BinaryReader crcReader{datagram.subspan(bodyLen, kUdpTrailerBytes)};
    const auto wireCrc = crcReader.ReadU32();
    if (!wireCrc.has_value() || wireCrc.value() != computedCrc)
    {
        return foundation::unexpected(
            foundation::Status{foundation::StatusCode::IntegrityCheckFailed});
    }

    foundation::BinaryReader reader{datagram.subspan(0U, bodyLen)};
    const auto magic = reader.ReadU32();
    const auto version = reader.ReadU16();
    const auto flags = reader.ReadU16();
    const auto freq = reader.ReadU32();
    const auto bw = reader.ReadU32();
    const auto sf = reader.ReadU8();
    const auto reserved = reader.ReadU8();
    const auto sync = reader.ReadU16();
    const auto rssi = reader.ReadU16();
    const auto snr = reader.ReadU8();
    const auto len = reader.ReadU8();
    if (!magic.has_value() || !version.has_value() || !flags.has_value() || !freq.has_value() ||
        !bw.has_value() || !sf.has_value() || !reserved.has_value() || !sync.has_value() ||
        !rssi.has_value() || !snr.has_value() || !len.has_value())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }
    if (magic.value() != kUdpMagic || version.value() != kUdpVersion ||
        (flags.value() & 0xFFFEU) != 0U || reserved.value() != 0U || len.value() == 0U ||
        reader.RemainingBytes() != len.value())
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MalformedPayload});
    }

    PipeRxFrame frame{};
    frame.rf = LoraRfParams{freq.value(), bw.value(), sf.value(), sync.value()};
    frame.rssiDbm = static_cast<std::int16_t>(rssi.value());
    frame.snrQuarterDb = static_cast<std::int8_t>(snr.value());
    frame.crcError = (flags.value() & 0x0001U) != 0U;
    frame.frameLen = len.value();
    if (const auto st = reader.ReadBytes(std::span<std::uint8_t>{frame.data.data(), len.value()});
        !st.is_ok())
    {
        return foundation::unexpected(st);
    }
    return frame;
}

} // namespace gbx::environment::mesh_radio_service
