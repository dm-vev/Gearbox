/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3SdSpiDevice.cpp
 *
 * SPI microSDHC/SDXC IBlockStorageDevice block I/O, erase, flush, and hot-eject.
 */

#include "gbx/Hardware/Realizations/Esp32S3SdSpiDevice.hpp"

#include <array>

namespace gbx::hardware::realizations
{
namespace
{

using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;

constexpr std::uint8_t kCmdStopTransmission = 12U;
constexpr std::uint8_t kCmdSendStatus = 13U;
constexpr std::uint8_t kCmdReadSingleBlock = 17U;
constexpr std::uint8_t kCmdReadMultipleBlock = 18U;
constexpr std::uint8_t kCmdWriteSingleBlock = 24U;
constexpr std::uint8_t kCmdWriteMultipleBlock = 25U;
constexpr std::uint8_t kCmdEraseWrBlkStart = 32U;
constexpr std::uint8_t kCmdEraseWrBlkEnd = 33U;
constexpr std::uint8_t kCmdErase = 38U;

constexpr std::uint8_t kTokenSingleBlock = 0xFEU;
constexpr std::uint8_t kTokenMultiWriteBlock = 0xFCU;
constexpr std::uint8_t kTokenStopTran = 0xFDU;
constexpr std::size_t kMaxBlocksPerTicket = 4U;

} // namespace

Esp32S3SdSpiDevice::Esp32S3SdSpiDevice(Esp32S3Spi2BusArbiter& arbiter, std::uint8_t sdClientSlot,
                                       SdSpiDriverConfig config, SdCardDetectCallback cardDetectFn,
                                       void* cardDetectCtx) noexcept
    : m_arbiter(arbiter)
    , m_clientSlot(sdClientSlot)
    , m_config(config)
    , m_cardDetectFn(cardDetectFn)
    , m_cardDetectCtx(cardDetectCtx)
{
}

Status Esp32S3SdSpiDevice::initialize() noexcept
{
    m_powerState = abstract::HardwarePowerState::Active;
    const auto gen = probe_media();
    return gen.has_value() ? Status::ok() : gen.error();
}

Status Esp32S3SdSpiDevice::set_power_state(abstract::HardwarePowerState targetState) noexcept
{
    if ((targetState == abstract::HardwarePowerState::PoweredOff ||
         targetState == abstract::HardwarePowerState::LowPowerStandby) &&
        m_mediaPresent.load(std::memory_order_acquire))
    {
        if (const Status flushSt = flush(); !flushSt.is_ok())
        {
            return flushSt;
        }
    }
    m_powerState = targetState;
    return Status::ok();
}

Expected<std::uint32_t> Esp32S3SdSpiDevice::probe_media() noexcept
{
    if (!CheckCardDetectPin())
    {
        if (m_mediaPresent.exchange(false, std::memory_order_acq_rel))
        {
            ++m_stats.media_removal_count;
            m_mediaGeneration.fetch_add(1U, std::memory_order_acq_rel);
        }
        m_geometry.total_blocks = 0ULL;
        return foundation::unexpected(Status{StatusCode::MediaRemoved});
    }
    if (const Status slowSt = m_arbiter.SetClientClockHz(m_clientSlot, m_config.initClockHz);
        !slowSt.is_ok())
    {
        return foundation::unexpected(slowSt);
    }
    m_activeClockHz = m_config.initClockHz;

    const auto lease = m_arbiter.AcquireBus(m_clientSlot, m_config.busTimeoutUs);
    if (!lease.has_value())
    {
        return foundation::unexpected(lease.error());
    }
    const Status initSt = RunIdentificationSequence(lease.value().ticketId);
    const Status relSt = m_arbiter.ReleaseBus(lease.value().ticketId);
    if (!initSt.is_ok())
    {
        if (m_mediaPresent.exchange(false, std::memory_order_acq_rel))
        {
            ++m_stats.media_removal_count;
            m_mediaGeneration.fetch_add(1U, std::memory_order_acq_rel);
        }
        return foundation::unexpected(initSt);
    }
    const Status fastSt =
        relSt.is_ok() ? m_arbiter.SetClientClockHz(m_clientSlot, m_config.transferClockHz) : relSt;
    if (!fastSt.is_ok())
    {
        return foundation::unexpected(fastSt);
    }
    m_activeClockHz = m_config.transferClockHz;
    return m_mediaGeneration.load(std::memory_order_acquire);
}

Status Esp32S3SdSpiDevice::read_card_identification(
    abstract::BlockCardIdentification& outId) const noexcept
{
    if (!m_mediaPresent.load(std::memory_order_acquire))
    {
        return StatusCode::MediaRemoved;
    }
    outId = m_cardId;
    return Status::ok();
}

Status Esp32S3SdSpiDevice::read_blocks(std::uint64_t firstBlock, std::size_t blockCount,
                                       std::span<std::uint8_t> destination) noexcept
{
    if (!m_mediaPresent.load(std::memory_order_acquire) || !CheckCardDetectPin())
    {
        return StatusCode::MediaRemoved;
    }
    if (blockCount == 0U)
    {
        return Status::ok();
    }
    if (blockCount > destination.size() / kSectorBytes || firstBlock >= m_geometry.total_blocks ||
        blockCount > (m_geometry.total_blocks - firstBlock))
    {
        return StatusCode::OutOfRange;
    }

    std::size_t done = 0U;
    while (done < blockCount)
    {
        const auto lease = m_arbiter.AcquireBus(m_clientSlot, m_config.busTimeoutUs);
        if (!lease.has_value())
        {
            return lease.error();
        }
        const std::uint32_t ticket = lease.value().ticketId;
        const std::size_t rem = blockCount - done;
        const std::size_t burstCap = (rem > kMaxBlocksPerTicket) ? kMaxBlocksPerTicket : rem;
        const bool multi = burstCap > 1U;
        const std::uint8_t cmd = multi ? kCmdReadMultipleBlock : kCmdReadSingleBlock;
        const auto r1 = SendCommand(ticket, cmd, TranslateBlockAddress(firstBlock + done), 0xFFU);
        Status status =
            (!r1.has_value())
                ? r1.error()
                : ((r1.value() == 0U) ? Status::ok() : Status{StatusCode::InputOutputError});
        std::size_t burstDone = 0U;
        while (status.is_ok() && burstDone < burstCap)
        {
            status =
                ReceiveDataBlock(ticket, destination.subspan(done * kSectorBytes, kSectorBytes));
            if (!status.is_ok())
            {
                break;
            }
            ++done;
            ++burstDone;
            ++m_stats.blocks_read;
            if (multi && burstDone < burstCap && m_arbiter.ShouldYield())
            {
                ++m_yieldCount;
                break;
            }
        }
        if (multi)
        {
            const auto stop = SendCommand(ticket, kCmdStopTransmission, 0U, 0xFFU);
            const Status ready = WaitCardReady(ticket);
            if (status.is_ok())
            {
                status = !stop ? stop.error()
                               : (*stop == 0U ? ready : Status{StatusCode::ProtocolError});
            }
        }
        const Status relSt = m_arbiter.ReleaseBus(ticket);
        if (!status.is_ok() || !relSt.is_ok())
        {
            return !status.is_ok() ? status : relSt;
        }
    }
    return Status::ok();
}

Status Esp32S3SdSpiDevice::write_blocks(std::uint64_t firstBlock, std::size_t blockCount,
                                        std::span<const std::uint8_t> source) noexcept
{
    if (!m_mediaPresent.load(std::memory_order_acquire) || !CheckCardDetectPin())
    {
        return StatusCode::MediaRemoved;
    }
    if (m_geometry.read_only || blockCount == 0U)
    {
        return m_geometry.read_only ? StatusCode::ReadOnlyFileSystem : StatusCode::Ok;
    }
    if (blockCount > source.size() / kSectorBytes || firstBlock >= m_geometry.total_blocks ||
        blockCount > (m_geometry.total_blocks - firstBlock))
    {
        return StatusCode::OutOfRange;
    }

    std::size_t done = 0U;
    while (done < blockCount)
    {
        const auto lease = m_arbiter.AcquireBus(m_clientSlot, m_config.busTimeoutUs);
        if (!lease.has_value())
        {
            return lease.error();
        }
        const std::uint32_t ticket = lease.value().ticketId;
        const std::size_t rem = blockCount - done;
        const std::size_t burstCap = (rem > kMaxBlocksPerTicket) ? kMaxBlocksPerTicket : rem;
        const bool multi = burstCap > 1U;
        const std::uint8_t cmd = multi ? kCmdWriteMultipleBlock : kCmdWriteSingleBlock;
        const auto r1 = SendCommand(ticket, cmd, TranslateBlockAddress(firstBlock + done), 0xFFU);
        Status status =
            (!r1.has_value())
                ? r1.error()
                : ((r1.value() == 0U) ? Status::ok() : Status{StatusCode::InputOutputError});
        std::size_t burstDone = 0U;
        while (status.is_ok() && burstDone < burstCap)
        {
            const std::uint8_t tok = multi ? kTokenMultiWriteBlock : kTokenSingleBlock;
            status = SendDataBlock(ticket, tok, source.subspan(done * kSectorBytes, kSectorBytes));
            if (!status.is_ok())
            {
                break;
            }
            ++done;
            ++burstDone;
            ++m_stats.blocks_written;
            if (multi && burstDone < burstCap && m_arbiter.ShouldYield())
            {
                ++m_yieldCount;
                break;
            }
        }
        if (multi)
        {
            const std::array<std::uint8_t, 2U> stopSeq{kTokenStopTran, 0xFFU};
            const auto stop = m_arbiter.Transfer(ticket, stopSeq, {});
            const auto ready = WaitCardReady(ticket);
            status = status.is_ok() ? (stop.is_ok() ? ready : stop) : status;
        }
        const Status relSt = m_arbiter.ReleaseBus(ticket);
        if (!status.is_ok() || !relSt.is_ok())
        {
            return !status.is_ok() ? status : relSt;
        }
    }
    return Status::ok();
}
Status Esp32S3SdSpiDevice::erase_blocks(std::uint64_t firstBlock, std::size_t blockCount) noexcept
{
    if (!m_mediaPresent.load(std::memory_order_acquire) || !CheckCardDetectPin())
    {
        return StatusCode::MediaRemoved;
    }
    if (m_geometry.read_only || blockCount == 0U)
    {
        return m_geometry.read_only ? StatusCode::ReadOnlyFileSystem : StatusCode::Ok;
    }
    if (firstBlock >= m_geometry.total_blocks ||
        blockCount > (m_geometry.total_blocks - firstBlock))
    {
        return StatusCode::OutOfRange;
    }
    const auto lease = m_arbiter.AcquireBus(m_clientSlot, m_config.busTimeoutUs);
    if (!lease.has_value())
    {
        return lease.error();
    }
    const std::uint32_t ticket = lease.value().ticketId;
    const auto rStart =
        SendCommand(ticket, kCmdEraseWrBlkStart, TranslateBlockAddress(firstBlock), 0xFFU);
    const auto rEnd = (rStart.has_value() && rStart.value() == 0U)
                          ? SendCommand(ticket, kCmdEraseWrBlkEnd,
                                        TranslateBlockAddress(firstBlock + blockCount - 1U), 0xFFU)
                          : rStart;
    const auto rErase =
        (rEnd.has_value() && rEnd.value() == 0U) ? SendCommand(ticket, kCmdErase, 0U, 0xFFU) : rEnd;
    const Status status = (rErase.has_value() && rErase.value() == 0U)
                              ? WaitCardReady(ticket)
                              : Status{StatusCode::InputOutputError};
    m_stats.blocks_erased += status.is_ok() ? blockCount : 0U;
    const Status relSt = m_arbiter.ReleaseBus(ticket);
    return status.is_ok() ? relSt : status;
}
Status Esp32S3SdSpiDevice::flush() noexcept
{
    if (!m_mediaPresent.load(std::memory_order_acquire) || !CheckCardDetectPin())
    {
        return StatusCode::MediaRemoved;
    }
    const auto lease = m_arbiter.AcquireBus(m_clientSlot, m_config.busTimeoutUs);
    if (!lease.has_value())
    {
        return lease.error();
    }
    const std::uint32_t ticket = lease.value().ticketId;
    Status st = WaitCardReady(ticket);
    if (st.is_ok())
    {
        const auto r1 = SendCommand(ticket, kCmdSendStatus, 0U, 0xFFU);
        std::array<std::uint8_t, 1U> r2Byte{};
        st = (!r1.has_value() || r1.value() != 0U) ? Status{StatusCode::InputOutputError}
                                                   : m_arbiter.Transfer(ticket, {}, r2Byte, 0xFFU);
        if (st.is_ok() && r2Byte[0] != 0U)
        {
            st = StatusCode::HardwareFault;
        }
    }
    const Status relSt = m_arbiter.ReleaseBus(ticket);
    return st.is_ok() ? relSt : st;
}
void Esp32S3SdSpiDevice::NotifyHotEject() noexcept
{
    m_stats.media_removal_count +=
        m_mediaPresent.exchange(false, std::memory_order_acq_rel) ? 1U : 0U;
    m_mediaGeneration.fetch_add(1U, std::memory_order_acq_rel);
    m_geometry.total_blocks = 0ULL;
}
bool Esp32S3SdSpiDevice::CheckCardDetectPin() const noexcept
{
    return (m_cardDetectFn == nullptr) ? true : m_cardDetectFn(m_cardDetectCtx);
}
std::uint32_t Esp32S3SdSpiDevice::TranslateBlockAddress(std::uint64_t blockIndex) const noexcept
{
    return m_highCapacity ? static_cast<std::uint32_t>(blockIndex)
                          : static_cast<std::uint32_t>(blockIndex * kSectorBytes);
}
} // namespace gbx::hardware::realizations
