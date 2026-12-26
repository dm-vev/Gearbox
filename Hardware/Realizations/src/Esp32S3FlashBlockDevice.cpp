/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3FlashBlockDevice.cpp
 *
 * Internal SPI1 NOR flash block storage realization with IRAM-resident
 * ICache/DCache suspend guards for XIP-safe reads, writes, and sector erases.
 */

#include "gbx/Hardware/Realizations/Esp32S3FlashBlockDevice.hpp"

#include <cstring>

#if defined(GEARBOX_TARGET_ESP32S3)
#define GBX_REALIZATION_IRAM_FN __attribute__((section(".iram1"), noinline))
#else
#define GBX_REALIZATION_IRAM_FN
#endif

namespace gbx::hardware::realizations
{
namespace
{

using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;

#if defined(GEARBOX_TARGET_ESP32S3)
extern "C"
{
    int esp_rom_spiflash_read(std::uint32_t srcAddr, std::uint32_t* dest, std::int32_t len);
    int esp_rom_spiflash_write(std::uint32_t destAddr, const std::uint32_t* src, std::int32_t len);
    int esp_rom_spiflash_erase_sector(std::uint32_t sectorNumber);
    std::uint32_t rom_Cache_Suspend_ICache(void);
    void Cache_Resume_ICache(std::uint32_t autoload);
    std::uint32_t rom_Cache_Suspend_DCache(void);
    void Cache_Resume_DCache(std::uint32_t autoload);
    void Cache_WriteBack_All(void);
    void Cache_Invalidate_DCache_All(void);
}

inline std::uint32_t DisableIrqsIram() noexcept
{
    std::uint32_t prevPs = 0U;
    __asm__ volatile("rsil %0, 15" : "=a"(prevPs) : : "memory");
    return prevPs;
}

inline void RestoreIrqsIram(std::uint32_t prevPs) noexcept
{
    __asm__ volatile("wsr.ps %0; rsync" : : "a"(prevPs) : "memory");
}

GBX_REALIZATION_IRAM_FN int RomSpiFlashEraseSafe(std::uint32_t sectorNum) noexcept
{
    const std::uint32_t prevPs = DisableIrqsIram();
    Cache_WriteBack_All();
    const std::uint32_t icacheAuto = rom_Cache_Suspend_ICache();
    const std::uint32_t dcacheAuto = rom_Cache_Suspend_DCache();
    const int rc = esp_rom_spiflash_erase_sector(sectorNum);
    Cache_Invalidate_DCache_All();
    Cache_Resume_DCache(dcacheAuto);
    Cache_Resume_ICache(icacheAuto);
    RestoreIrqsIram(prevPs);
    return rc;
}

GBX_REALIZATION_IRAM_FN int RomSpiFlashReadSafe(std::uint32_t srcAddr, std::uint32_t* dst,
                                                std::int32_t len) noexcept
{
    const std::uint32_t prevPs = DisableIrqsIram();
    Cache_WriteBack_All();
    const std::uint32_t icacheAuto = rom_Cache_Suspend_ICache();
    const std::uint32_t dcacheAuto = rom_Cache_Suspend_DCache();
    const int rc = esp_rom_spiflash_read(srcAddr, dst, len);
    Cache_Resume_DCache(dcacheAuto);
    Cache_Resume_ICache(icacheAuto);
    RestoreIrqsIram(prevPs);
    return rc;
}

GBX_REALIZATION_IRAM_FN int RomSpiFlashWriteSafe(std::uint32_t dstAddr, const std::uint32_t* src,
                                                 std::int32_t len) noexcept
{
    const std::uint32_t prevPs = DisableIrqsIram();
    Cache_WriteBack_All();
    const std::uint32_t icacheAuto = rom_Cache_Suspend_ICache();
    const std::uint32_t dcacheAuto = rom_Cache_Suspend_DCache();
    const int rc = esp_rom_spiflash_write(dstAddr, src, len);
    Cache_Invalidate_DCache_All();
    Cache_Resume_DCache(dcacheAuto);
    Cache_Resume_ICache(icacheAuto);
    RestoreIrqsIram(prevPs);
    return rc;
}
#endif

} // namespace

Esp32S3FlashBlockDevice::Esp32S3FlashBlockDevice(INorFlashPort* port) noexcept
    : m_port(port)
{
}

Status Esp32S3FlashBlockDevice::initialize() noexcept
{
    if (m_port != nullptr)
    {
        const std::uint32_t secBytes = m_port->EraseSectorBytes();
        const std::uint32_t totalBytes = m_port->PartitionSizeBytes();
        if (secBytes == 0U || totalBytes < secBytes || (totalBytes % secBytes) != 0U)
        {
            return StatusCode::InvalidArgument;
        }
        m_geometry.block_size_bytes = secBytes;
        m_geometry.total_blocks = totalBytes / secBytes;
    }
    else
    {
        m_geometry.block_size_bytes = kDefaultSectorBytes;
        m_geometry.total_blocks = kDefaultPartitionBytes / kDefaultSectorBytes;
    }
    m_geometry.removable_media = false;
    m_geometry.optimal_transfer_blocks = 1U;
    m_geometry.erase_sector_blocks = 1U;
    m_powerState = abstract::HardwarePowerState::Active;
    m_initialized = true;
    m_generation = 1U;
    return Status::ok();
}

Status Esp32S3FlashBlockDevice::set_power_state(abstract::HardwarePowerState targetState) noexcept
{
    m_powerState = targetState;
    return Status::ok();
}

Expected<std::uint32_t> Esp32S3FlashBlockDevice::probe_media() noexcept
{
    const Status st = m_initialized ? Status::ok() : initialize();
    return st.is_ok() ? Expected<std::uint32_t>{m_generation}
                      : Expected<std::uint32_t>{foundation::unexpected(st)};
}

Status Esp32S3FlashBlockDevice::read_card_identification(
    abstract::BlockCardIdentification& outId) const noexcept
{
    if (!m_initialized)
    {
        return StatusCode::InvalidState;
    }
    outId = abstract::BlockCardIdentification{};
    outId.media_kind = abstract::BlockMediaKind::InternalSpiNorFlash;
    outId.product_name = {'N', 'O', 'R', 'F', 'S', '\0'};
    outId.max_bus_clock_hz = 80000000U;
    return Status::ok();
}

Status Esp32S3FlashBlockDevice::read_blocks(std::uint64_t firstBlock, std::size_t blockCount,
                                            std::span<std::uint8_t> destination) noexcept
{
    if (!m_initialized)
    {
        return StatusCode::InvalidState;
    }
    if (blockCount == 0U)
    {
        return Status::ok();
    }
    if (firstBlock >= m_geometry.total_blocks ||
        blockCount > (m_geometry.total_blocks - firstBlock) ||
        destination.size() < (blockCount * m_geometry.block_size_bytes))
    {
        return StatusCode::OutOfRange;
    }
    const std::uint32_t offset =
        static_cast<std::uint32_t>(firstBlock * m_geometry.block_size_bytes);
    const Status st =
        ReadRaw(offset, destination.subspan(0U, blockCount * m_geometry.block_size_bytes));
    m_stats.blocks_read += st.is_ok() ? blockCount : 0U;
    return st;
}

Status Esp32S3FlashBlockDevice::write_blocks(std::uint64_t firstBlock, std::size_t blockCount,
                                             std::span<const std::uint8_t> source) noexcept
{
    if (!m_initialized)
    {
        return StatusCode::InvalidState;
    }
    if (m_geometry.read_only)
    {
        return StatusCode::ReadOnlyFileSystem;
    }
    if (blockCount == 0U)
    {
        return Status::ok();
    }
    if (firstBlock >= m_geometry.total_blocks ||
        blockCount > (m_geometry.total_blocks - firstBlock) ||
        source.size() < (blockCount * m_geometry.block_size_bytes))
    {
        return StatusCode::OutOfRange;
    }
    for (std::size_t i = 0U; i < blockCount; ++i)
    {
        const std::uint32_t sec = static_cast<std::uint32_t>(firstBlock + i);
        if (const Status erSt = erase_blocks(sec, 1U); !erSt.is_ok())
        {
            return erSt;
        }
        const auto slice =
            source.subspan(i * m_geometry.block_size_bytes, m_geometry.block_size_bytes);
        if (const Status wrSt = ProgramRaw(sec * m_geometry.block_size_bytes, slice); !wrSt.is_ok())
        {
            return wrSt;
        }
        ++m_stats.blocks_written;
    }
    return Status::ok();
}

Status Esp32S3FlashBlockDevice::erase_blocks(std::uint64_t firstBlock,
                                             std::size_t blockCount) noexcept
{
    if (!m_initialized || m_geometry.read_only)
    {
        return !m_initialized ? StatusCode::InvalidState : StatusCode::ReadOnlyFileSystem;
    }
    if (blockCount == 0U)
    {
        return Status::ok();
    }
    if (firstBlock >= m_geometry.total_blocks ||
        blockCount > (m_geometry.total_blocks - firstBlock))
    {
        return StatusCode::OutOfRange;
    }
    for (std::size_t i = 0U; i < blockCount; ++i)
    {
        const std::uint32_t sec = static_cast<std::uint32_t>(firstBlock + i);
        if (m_port != nullptr)
        {
            if (const Status st = m_port->EraseSector(sec); !st.is_ok())
            {
                return st;
            }
        }
        else
        {
#if defined(GEARBOX_TARGET_ESP32S3)
            if (RomSpiFlashEraseSafe((kDefaultPartitionOffset / kDefaultSectorBytes) + sec) != 0)
            {
                return StatusCode::InputOutputError;
            }
#else
            return StatusCode::NotSupported;
#endif
        }
        ++m_stats.blocks_erased;
    }
    return Status::ok();
}

Status Esp32S3FlashBlockDevice::flush() noexcept
{
    return !m_initialized ? Status{StatusCode::InvalidState}
                          : ((m_port != nullptr) ? m_port->Flush() : Status::ok());
}

Status Esp32S3FlashBlockDevice::ReadRaw(std::uint32_t offsetBytes,
                                        std::span<std::uint8_t> dst) noexcept
{
    if (m_port != nullptr)
    {
        return m_port->ReadBytes(offsetBytes, dst);
    }
#if defined(GEARBOX_TARGET_ESP32S3)
    if ((offsetBytes & 3U) != 0U || (dst.size() & 3U) != 0U ||
        (reinterpret_cast<std::uintptr_t>(dst.data()) & 3U) != 0U)
    {
        return StatusCode::InvalidArgument;
    }
    return (RomSpiFlashReadSafe(kDefaultPartitionOffset + offsetBytes,
                                reinterpret_cast<std::uint32_t*>(dst.data()),
                                static_cast<std::int32_t>(dst.size())) == 0)
               ? Status::ok()
               : Status{StatusCode::InputOutputError};
#else
    (void)offsetBytes;
    (void)dst;
    return StatusCode::NotSupported;
#endif
}

Status Esp32S3FlashBlockDevice::ProgramRaw(std::uint32_t offsetBytes,
                                           std::span<const std::uint8_t> src) noexcept
{
    if (m_port != nullptr)
    {
        return m_port->ProgramBytes(offsetBytes, src);
    }
#if defined(GEARBOX_TARGET_ESP32S3)
    if ((offsetBytes & 3U) != 0U || (src.size() & 3U) != 0U ||
        (reinterpret_cast<std::uintptr_t>(src.data()) & 3U) != 0U)
    {
        return StatusCode::InvalidArgument;
    }
    return (RomSpiFlashWriteSafe(kDefaultPartitionOffset + offsetBytes,
                                 reinterpret_cast<const std::uint32_t*>(src.data()),
                                 static_cast<std::int32_t>(src.size())) == 0)
               ? Status::ok()
               : Status{StatusCode::InputOutputError};
#else
    (void)offsetBytes;
    (void)src;
    return StatusCode::NotSupported;
#endif
}

} // namespace gbx::hardware::realizations
