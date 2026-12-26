/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Environment Daemon (World1)
 * Module: GbxEnvironment
 * File:   VirtualLoraPipe.hpp
 *
 * In-memory virtual LoRa RF medium matching center frequency, bandwidth,
 * spreading factor, and sync word with fault injection and CRC-32 UDP
 * datagram serialization ("GBLP"). Zero heap allocation.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::environment::mesh_radio_service
{

/// RF tuning parameters that must match for two endpoints to exchange frames.
struct LoraRfParams
{
    std::uint32_t centerFreqHz{869525000U};
    std::uint32_t bandwidthHz{250000U};
    std::uint8_t spreadingFactor{11U};
    std::uint16_t syncWord{0x2B24U};

    [[nodiscard]] constexpr bool Matches(const LoraRfParams& other) const noexcept
    {
        return centerFreqHz == other.centerFreqHz && bandwidthHz == other.bandwidthHz &&
               spreadingFactor == other.spreadingFactor && syncWord == other.syncWord;
    }
};

/// Deterministic packet-drop, CRC-error, and channel-busy fault injection knobs.
struct PipeFaultConfig
{
    std::uint32_t dropEveryNth{0U};
    std::uint32_t crcErrorEveryNth{0U};
    bool dropNext{false};
    bool crcErrorNext{false};
    bool forceChannelBusy{false};
};

/// Single received LoRa frame plus link-quality metadata and CRC status.
struct PipeRxFrame
{
    static constexpr std::size_t kMaxFrameBytes = 255U;

    LoraRfParams rf{};
    std::int16_t rssiDbm{-80};
    std::int8_t snrQuarterDb{32};
    bool crcError{false};
    std::uint16_t frameLen{0U};
    std::array<std::uint8_t, kMaxFrameBytes> data{};

    [[nodiscard]] std::span<const std::uint8_t> DataSpan() const noexcept
    {
        return std::span<const std::uint8_t>{data.data(), frameLen};
    }
};

/// In-memory virtual LoRa RF medium matching freq/BW/SF/sync-word with fault injection
/// and CRC-32 framed UDP datagram serialization ("GBLP").
class VirtualLoraPipe
{
public:
    static constexpr std::size_t kMaxEndpoints = 8U;
    static constexpr std::size_t kEndpointQueueCapacity = 16U;
    static constexpr std::uint32_t kUdpMagic = 0x504C4247U;
    static constexpr std::uint16_t kUdpVersion = 1U;
    static constexpr std::size_t kUdpHeaderBytes = 24U;
    static constexpr std::size_t kUdpTrailerBytes = 4U;
    static constexpr std::size_t kMaxUdpDatagramBytes =
        kUdpHeaderBytes + PipeRxFrame::kMaxFrameBytes + kUdpTrailerBytes;

    VirtualLoraPipe() noexcept = default;

    [[nodiscard]] foundation::Expected<std::uint8_t>
    RegisterEndpoint(const LoraRfParams& rf) noexcept;
    [[nodiscard]] foundation::Status UpdateEndpointRf(std::uint8_t endpointId,
                                                      const LoraRfParams& rf) noexcept;

    [[nodiscard]] foundation::Status Transmit(std::uint8_t senderEndpointId, const LoraRfParams& rf,
                                              std::span<const std::uint8_t> bytes,
                                              std::int16_t rssiDbm = -80,
                                              std::int8_t snrQuarterDb = 32) noexcept;

    [[nodiscard]] foundation::Expected<bool> Receive(std::uint8_t endpointId,
                                                     PipeRxFrame& outFrame) noexcept;

    [[nodiscard]] bool IsChannelBusy(std::uint8_t endpointId) const noexcept;
    void SetFaultConfig(const PipeFaultConfig& config) noexcept;
    [[nodiscard]] const PipeFaultConfig& FaultConfig() const noexcept { return m_faults; }
    void Reset() noexcept;

    [[nodiscard]] static foundation::Expected<std::size_t>
    EncodeUdpDatagram(const LoraRfParams& rf, std::span<const std::uint8_t> frameBytes,
                      std::int16_t rssiDbm, std::int8_t snrQuarterDb, bool crcError,
                      std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static foundation::Expected<PipeRxFrame>
    DecodeUdpDatagram(std::span<const std::uint8_t> datagram) noexcept;

    [[nodiscard]] std::uint64_t TxCount() const noexcept { return m_txCount; }
    [[nodiscard]] std::uint64_t DroppedCount() const noexcept { return m_droppedCount; }
    [[nodiscard]] std::uint64_t CrcInjectedCount() const noexcept { return m_crcInjectedCount; }
    [[nodiscard]] std::uint64_t MismatchedSkipped() const noexcept { return m_mismatchedSkipped; }

private:
    struct EndpointState
    {
        bool active{false};
        LoraRfParams rf{};
        std::array<PipeRxFrame, kEndpointQueueCapacity> queue{};
        std::size_t head{0U};
        std::size_t count{0U};
    };

    [[nodiscard]] bool ShouldDrop() noexcept;
    [[nodiscard]] bool ShouldInjectCrcError() noexcept;
    void PushFrame(EndpointState& target, const PipeRxFrame& frame) noexcept;

    std::array<EndpointState, kMaxEndpoints> m_endpoints{};
    PipeFaultConfig m_faults{};
    std::uint64_t m_txCount{0ULL};
    std::uint64_t m_droppedCount{0ULL};
    std::uint64_t m_crcInjectedCount{0ULL};
    std::uint64_t m_mismatchedSkipped{0ULL};
};

} // namespace gbx::environment::mesh_radio_service
