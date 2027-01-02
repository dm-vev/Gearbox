/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests (Host ASan/UBSan Verification Harness)
 * Module: TestStage1StorageClock
 * File:   Stage1StorageHarness.hpp
 *
 * Virtual SDHC card and SPI2 port for Stage 1 storage tests.
 */
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Spi2BusArbiter.hpp"

namespace gbx::stage1_test
{

class VirtualSdhcSpiPort final : public hardware::realizations::ISpi2HardwarePort
{
public:
    static constexpr std::uint32_t kSectorBytes = 512U;

    explicit VirtualSdhcSpiPort(std::span<std::uint8_t> imageBytes,
                                std::uint32_t serial = 0x12345678U) noexcept
        : m_image(imageBytes)
        , m_totalSectors(static_cast<std::uint32_t>(imageBytes.size() / kSectorBytes))
        , m_serial(serial)
    {
    }

    [[nodiscard]] foundation::Status InitializePins(std::uint8_t, std::uint8_t,
                                                    std::uint8_t) noexcept override
    {
        return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Status ConfigureChipSelectPin(std::uint8_t csGpio,
                                                            bool) noexcept override
    {
        if (csGpio < m_csAsserted.size())
        {
            m_csAsserted[csGpio] = false;
        }
        return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Status SetChipSelectAsserted(std::uint8_t csGpio, bool asserted,
                                                           bool) noexcept override
    {
        if (csGpio >= m_csAsserted.size())
        {
            return foundation::StatusCode::InvalidArgument;
        }
        m_csAsserted[csGpio] = asserted;
        if (std::count(m_csAsserted.begin(), m_csAsserted.end(), true) > 1)
        {
            m_csOverlapDetected = true;
        }
        m_sdSelected = m_csAsserted[hardware::realizations::Esp32S3Spi2Pins::kMicroSdCsGpio];
        if (!m_sdSelected)
        {
            m_cmdIndex = m_txRespLen = m_txRespPos = 0U;
            m_rxStage = RxStage::Idle;
            m_inMultiRead = false;
            m_inMultiWrite = false;
        }
        return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Status ConfigureClockMode(std::uint32_t clockHz, std::uint8_t spiMode,
                                                        bool) noexcept override
    {
        m_lastClockHz = clockHz;
        m_lastSpiMode = spiMode;
        return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Status TransferBytes(std::span<const std::uint8_t> txBytes,
                                                   std::span<std::uint8_t> rxBytes,
                                                   std::uint8_t txFillByte,
                                                   std::uint32_t) noexcept override
    {
        const std::size_t n = std::max(txBytes.size(), rxBytes.size());
        for (std::size_t i = 0U; i < n; ++i)
        {
            const std::uint8_t tx = (i < txBytes.size()) ? txBytes[i] : txFillByte;
            if (!m_sdSelected && tx == 0xFFU)
            {
                ++m_unselectedDummyBytes;
            }
            const std::uint8_t rx = m_sdSelected && m_cardInserted ? ProcessSdByte(tx) : 0xFFU;
            if (i < rxBytes.size())
            {
                rxBytes[i] = rx;
            }
        }
        return foundation::Status::ok();
    }

    [[nodiscard]] std::uint64_t CurrentTimeUs() const noexcept override { return m_timeUs; }
    void PauseSpin() noexcept override { m_timeUs += 1000ULL; }

    bool m_cardInserted{true};
    bool m_csOverlapDetected{false};
    std::uint32_t m_lastClockHz{0U};
    std::uint8_t m_lastSpiMode{0U};
    std::uint32_t m_unselectedDummyBytes{0U};
    std::uint64_t m_timeUs{10000ULL};
    std::uint32_t m_stopCount{0U};
    std::uint8_t m_stopR1{0U};

private:
    enum class RxStage : std::uint8_t
    {
        Idle = 0U,
        WaitWriteToken = 1U,
        ReceiveWriteData = 2U,
        ReceiveWriteCrc = 3U,
    };

    void QueueByte(std::uint8_t b) noexcept
    {
        if (m_txRespLen < m_txResp.size())
        {
            m_txResp[m_txRespLen++] = b;
        }
    }

    void QueueDataBlock(std::span<const std::uint8_t> block) noexcept
    {
        QueueByte(0xFEU);
        for (const std::uint8_t b : block)
        {
            QueueByte(b);
        }
        QueueByte(0x00U);
        QueueByte(0x00U);
    }

    void QueueSector(std::uint32_t lba) noexcept
    {
        if (lba < m_totalSectors)
        {
            QueueDataBlock(
                m_image.subspan(static_cast<std::size_t>(lba) * kSectorBytes, kSectorBytes));
        }
    }

    void QueueCardRegister(bool isCid) noexcept
    {
        QueueByte(0x00U);
        std::array<std::uint8_t, 16U> blk{};
        if (!isCid)
        {
            blk[0] = 0x40U;
            const std::uint32_t cSize =
                (m_totalSectors >= 1024U) ? ((m_totalSectors / 1024U) - 1U) : 0U;
            blk[7] = static_cast<std::uint8_t>((cSize >> 16U) & 0x3FU);
            blk[8] = static_cast<std::uint8_t>((cSize >> 8U) & 0xFFU);
            blk[9] = static_cast<std::uint8_t>(cSize & 0xFFU);
        }
        else
        {
            blk[0] = 0x47U;
            blk[1] = 'G';
            blk[2] = 'B';
            std::memcpy(blk.data() + 3U, "GBXSD", 5U);
            blk[8] = 0x10U;
            foundation::write_big_endian_u32(blk.data() + 9U, m_serial);
            blk[13] = 0x01U;
            blk[14] = 0xA6U;
        }
        QueueDataBlock(blk);
    }

    void DispatchCommand() noexcept
    {
        const std::uint8_t cmd = m_cmdBuf[0] & 0x3FU;
        const std::uint32_t arg = foundation::read_big_endian_u32(m_cmdBuf.data() + 1U);
        m_txRespPos = m_txRespLen = 0U;

        if (m_expectAppCmd)
        {
            m_expectAppCmd = false;
            if (cmd == 41U)
            {
                m_inIdle = false;
                QueueByte(0x00U);
                return;
            }
        }
        switch (cmd)
        {
        case 0U:
            m_inIdle = true;
            QueueByte(0x01U);
            break;
        case 8U:
            QueueByte(0x01U);
            QueueByte(0x00U);
            QueueByte(0x00U);
            QueueByte(0x01U);
            QueueByte(static_cast<std::uint8_t>(arg & 0xFFU));
            break;
        case 55U:
            m_expectAppCmd = true;
            QueueByte(m_inIdle ? 0x01U : 0x00U);
            break;
        case 58U:
            QueueByte(0x00U);
            QueueByte(0xC0U);
            QueueByte(0xFFU);
            QueueByte(0x80U);
            QueueByte(0x00U);
            break;
        case 9U:
        case 10U:
            QueueCardRegister(cmd == 10U);
            break;
        case 12U:
            ++m_stopCount;
            m_inMultiRead = false;
            QueueByte(0xFFU); // CMD12 stuff byte precedes R1.
            QueueByte(m_stopR1);
            break;
        case 13U:
            QueueByte(0x00U);
            QueueByte(0x00U);
            break;
        case 17U:
        case 18U:
            m_inMultiRead = (cmd == 18U);
            m_curLba = arg;
            QueueByte(0x00U);
            QueueSector(m_curLba++);
            break;
        case 24U:
        case 25U:
            m_inMultiWrite = (cmd == 25U);
            m_curLba = arg;
            m_rxStage = RxStage::WaitWriteToken;
            QueueByte(0x00U);
            break;
        default:
            QueueByte((cmd == 32U || cmd == 33U || cmd == 38U) ? 0x00U : 0x04U);
        }
    }

    std::uint8_t ProcessSdByte(std::uint8_t tx) noexcept
    {
        // CMD12 arrives on MOSI while the card still streams sectors on MISO.
        if (m_rxStage == RxStage::Idle && (m_cmdIndex > 0U || (tx & 0xC0U) == 0x40U))
        {
            m_cmdBuf[m_cmdIndex++] = tx;
            if (m_cmdIndex == m_cmdBuf.size())
            {
                m_cmdIndex = 0U;
                DispatchCommand();
            }
            return 0xFFU;
        }
        if (m_txRespPos < m_txRespLen)
        {
            const std::uint8_t b = m_txResp[m_txRespPos++];
            if (m_txRespPos >= m_txRespLen && m_inMultiRead)
            {
                m_txRespPos = m_txRespLen = 0U;
                QueueSector(m_curLba++);
            }
            return b;
        }
        if (m_rxStage == RxStage::WaitWriteToken)
        {
            if (tx == 0xFEU || tx == 0xFCU)
            {
                m_writePos = 0U;
                m_rxStage = RxStage::ReceiveWriteData;
            }
            else if (tx == 0xFDU && m_inMultiWrite)
            {
                m_inMultiWrite = false;
                m_rxStage = RxStage::Idle;
            }
            return 0xFFU;
        }
        if (m_rxStage == RxStage::ReceiveWriteData)
        {
            m_writeBuf[m_writePos++] = tx;
            if (m_writePos >= kSectorBytes)
            {
                if (m_curLba < m_totalSectors)
                {
                    std::memcpy(m_image.data() +
                                    (static_cast<std::size_t>(m_curLba) * kSectorBytes),
                                m_writeBuf.data(), kSectorBytes);
                }
                ++m_curLba;
                m_crcBytesLeft = 2U;
                m_rxStage = RxStage::ReceiveWriteCrc;
            }
            return 0xFFU;
        }
        if (m_rxStage == RxStage::ReceiveWriteCrc)
        {
            if (--m_crcBytesLeft == 0U)
            {
                m_txRespPos = m_txRespLen = 0U;
                QueueByte(0x05U);
                m_rxStage = m_inMultiWrite ? RxStage::WaitWriteToken : RxStage::Idle;
            }
        }
        return 0xFFU;
    }

    std::span<std::uint8_t> m_image{};
    std::uint32_t m_totalSectors{0U};
    std::uint32_t m_serial{0x12345678U};
    std::array<bool, 49U> m_csAsserted{};
    bool m_sdSelected{false};
    bool m_inIdle{true};
    bool m_expectAppCmd{false};
    bool m_inMultiRead{false};
    bool m_inMultiWrite{false};
    std::uint32_t m_curLba{0U};
    std::array<std::uint8_t, 6U> m_cmdBuf{};
    std::size_t m_cmdIndex{0U};
    std::array<std::uint8_t, 520U> m_txResp{};
    std::size_t m_txRespPos{0U};
    std::size_t m_txRespLen{0U};
    RxStage m_rxStage{RxStage::Idle};
    std::array<std::uint8_t, kSectorBytes> m_writeBuf{};
    std::size_t m_writePos{0U};
    std::uint8_t m_crcBytesLeft{0U};
};

} // namespace gbx::stage1_test
