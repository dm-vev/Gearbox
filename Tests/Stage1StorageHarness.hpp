/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests (Host ASan/UBSan Verification Harness)
 * Module: TestStage1StorageClock
 * File:   Stage1StorageHarness.hpp
 *
 * Deterministic host hardware test doubles for Stage 1 verification:
 *   - MockSpi2Port (tracks CS exclusivity, clock/mode switches, dummy bytes)
 *   - VirtualSdhcCard (full SDHC SPI protocol responder:
 * CMD0/8/9/10/12/13/17/18/24/25/55/58/ACMD41)
 *   - MockRtcHardwarePort (simulates RTC counter + warm/cold RTC slow memory + wake timer)
 *   - VfsFileAdapter (bridges Kernel VfsRouter to Layer 3 IStorageFileAdapter)
 */

#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Spi2BusArbiter.hpp"

namespace gbx::stage1_test
{

// Full wire-level SDHC SPI protocol state machine backed by a caller-provided sector buffer.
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
        std::uint32_t activeCount = 0U;
        for (const bool flag : m_csAsserted)
        {
            activeCount += flag ? 1U : 0U;
        }
        if (activeCount > 1U)
        {
            m_csOverlapDetected = true;
        }
        m_sdSelected = m_csAsserted[hardware::realizations::Esp32S3Spi2Pins::kMicroSdCsGpio];
        if (!m_sdSelected)
        {
            m_cmdIndex = 0U;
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
        ++m_configChangeCount;
        return foundation::Status::ok();
    }

    [[nodiscard]] foundation::Status TransferBytes(std::span<const std::uint8_t> txBytes,
                                                   std::span<std::uint8_t> rxBytes,
                                                   std::uint8_t txFillByte,
                                                   std::uint32_t) noexcept override
    {
        const std::size_t n = (txBytes.size() > rxBytes.size()) ? txBytes.size() : rxBytes.size();
        for (std::size_t i = 0U; i < n; ++i)
        {
            const std::uint8_t tx = (i < txBytes.size()) ? txBytes[i] : txFillByte;
            std::uint8_t rx = 0xFFU;
            if (!m_sdSelected)
            {
                if (tx == 0xFFU)
                {
                    ++m_unselectedDummyBytes;
                }
            }
            else if (m_cardInserted)
            {
                rx = ProcessSdByte(tx);
            }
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
    std::uint32_t m_configChangeCount{0U};
    std::uint32_t m_unselectedDummyBytes{0U};
    std::uint64_t m_timeUs{10000ULL};
    std::uint32_t m_cmdCount{0U};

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
        ++m_cmdCount;
        m_txRespPos = 0U;
        m_txRespLen = 0U;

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
        if (cmd == 0U)
        {
            m_inIdle = true;
            QueueByte(0x01U);
        }
        else if (cmd == 8U)
        {
            QueueByte(0x01U);
            QueueByte(0x00U);
            QueueByte(0x00U);
            QueueByte(0x01U);
            QueueByte(static_cast<std::uint8_t>(arg & 0xFFU));
        }
        else if (cmd == 55U)
        {
            m_expectAppCmd = true;
            QueueByte(m_inIdle ? 0x01U : 0x00U);
        }
        else if (cmd == 58U)
        {
            QueueByte(0x00U);
            QueueByte(0xC0U);
            QueueByte(0xFFU);
            QueueByte(0x80U);
            QueueByte(0x00U);
        }
        else if (cmd == 9U || cmd == 10U)
        {
            QueueCardRegister(cmd == 10U);
        }
        else if (cmd == 12U)
        {
            m_inMultiRead = false;
            QueueByte(0x00U);
        }
        else if (cmd == 13U)
        {
            QueueByte(0x00U);
            QueueByte(0x00U);
        }
        else if (cmd == 17U || cmd == 18U)
        {
            m_inMultiRead = (cmd == 18U);
            m_curLba = arg;
            QueueByte(0x00U);
            QueueSector(m_curLba++);
        }
        else if (cmd == 24U || cmd == 25U)
        {
            m_inMultiWrite = (cmd == 25U);
            m_curLba = arg;
            m_rxStage = RxStage::WaitWriteToken;
            QueueByte(0x00U);
        }
        else
        {
            QueueByte((cmd == 32U || cmd == 33U || cmd == 38U) ? 0x00U : 0x04U);
        }
    }

    std::uint8_t ProcessSdByte(std::uint8_t tx) noexcept
    {
        if (m_txRespPos < m_txRespLen && m_rxStage != RxStage::ReceiveWriteData &&
            m_rxStage != RxStage::ReceiveWriteCrc)
        {
            const std::uint8_t b = m_txResp[m_txRespPos++];
            if (m_txRespPos >= m_txRespLen && m_inMultiRead)
            {
                m_txRespPos = 0U;
                m_txRespLen = 0U;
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
                m_txRespPos = 0U;
                m_txRespLen = 0U;
                QueueByte(0x05U);
                m_rxStage = m_inMultiWrite ? RxStage::WaitWriteToken : RxStage::Idle;
            }
            return 0xFFU;
        }
        if (m_cmdIndex > 0U || ((tx & 0xC0U) == 0x40U))
        {
            m_cmdBuf[m_cmdIndex++] = tx;
            if (m_cmdIndex == 6U)
            {
                m_cmdIndex = 0U;
                DispatchCommand();
            }
            return 0xFFU;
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
