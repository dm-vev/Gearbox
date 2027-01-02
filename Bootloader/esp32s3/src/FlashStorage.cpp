/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Bootloader (ESP32-S3 World0)
 * Module: GbxBootloader
 * File:   FlashStorage.cpp
 *
 * Implements IBootFlashStorage over ESP32-S3 ROM SPI1 flash routines using an
 * IRAM-resident RAII cache-suspend guard and 256-byte aligned bounce buffer
 * for safe XIP-concurrent erase/write operations. Zero heap allocation.
 */

#include "gbx/Bootloader/Esp32S3/FlashStorage.hpp"

#include <cstring>

#include "gbx/Bootloader/BootPartitionTable.hpp"
#include "gbx/Bootloader/Esp32S3/RomApi.hpp"

#if defined(__XTENSA__)
#define GBX_IRAM_FLASH_FN __attribute__((section(".iram1"), noinline))
#else
#define GBX_IRAM_FLASH_FN
#endif

namespace gbx::bootloader::esp32s3
{
namespace
{

alignas(4) u8 g_bounceBuffer[256];

#if defined(__XTENSA__)
class CacheSuspendGuard
{
public:
    GBX_IRAM_FLASH_FN explicit CacheSuspendGuard(bool active) noexcept
        : m_active(active)
    {
        if (m_active)
        {
            asm volatile("rsil %0, 15" : "=a"(m_savedPs)::"memory");
            m_icacheAutoload = rom_Cache_Suspend_ICache();
            m_dcacheAutoload = rom_Cache_Suspend_DCache();
        }
    }

    GBX_IRAM_FLASH_FN ~CacheSuspendGuard() noexcept
    {
        if (m_active)
        {
            Cache_Invalidate_DCache_All();
            Cache_Resume_DCache(m_dcacheAutoload);
            Cache_Resume_ICache(m_icacheAutoload);
            asm volatile("wsr.ps %0; rsync" ::"a"(m_savedPs) : "memory");
        }
    }

    CacheSuspendGuard(const CacheSuspendGuard&) = delete;
    CacheSuspendGuard& operator=(const CacheSuspendGuard&) = delete;

private:
    u32 m_savedPs{};
    bool m_active{false};
    u32 m_icacheAutoload{0};
    u32 m_dcacheAutoload{0};
};
#endif

} // namespace

Status FlashStorage::Init() noexcept
{
    if (m_initialized)
    {
        return Status::ok();
    }

#if defined(__XTENSA__)
    if (!m_useCacheSuspend)
    {
        spi_flash_attach(0, false);
    }

    if (esp_rom_spiflash_config_param(0, kInternalFlashTotalBytes, kFlashMmuPageBytes,
                                      kDefaultFlashSectorBytes, 256,
                                      0xFFFF) != RomSpiFlashResult::Ok ||
        esp_rom_spiflash_unlock() != RomSpiFlashResult::Ok)
    {
        return StatusCode::InputOutputError;
    }
#endif

    m_initialized = true;
    return Status::ok();
}

u32 FlashStorage::TotalBytes() const noexcept
{
    return kInternalFlashTotalBytes;
}

u32 FlashStorage::SectorBytes() const noexcept
{
    return kDefaultFlashSectorBytes;
}

GBX_IRAM_FLASH_FN Status FlashStorage::Read(u32 offset, u8* dst, usize len) noexcept
{
    if (len == 0)
    {
        return Status::ok();
    }

    if (dst == nullptr)
    {
        return StatusCode::InvalidArgument;
    }

    if (!IsRangeInPartition(kInternalFlashTotalBytes, offset, len))
    {
        return StatusCode::OutOfRange;
    }

#if defined(__XTENSA__)
    const CacheSuspendGuard guard(m_useCacheSuspend);
    const uintptr_t dstAddr = reinterpret_cast<uintptr_t>(dst);
    const bool fastAligned = ((offset & 3) == 0) && ((len & 3) == 0) && ((dstAddr & 3) == 0);

    if (fastAligned)
    {
        const RomSpiFlashResult res =
            esp_rom_spiflash_read(offset, reinterpret_cast<u32*>(dst), static_cast<i32>(len));
        return (res == RomSpiFlashResult::Ok) ? Status::ok() : StatusCode::InputOutputError;
    }

    usize remaining = len;
    u32 currentOffset = offset;
    u8* currentDst = dst;

    while (remaining > 0)
    {
        const u32 alignedOffset = currentOffset & ~u32{3};
        const u32 lead = currentOffset - alignedOffset;
        const usize avail = sizeof(g_bounceBuffer) - lead;
        const usize copyLen = (remaining < avail) ? remaining : avail;
        const usize readLen = (lead + copyLen + 3) & ~usize{3};

        const RomSpiFlashResult res = esp_rom_spiflash_read(
            alignedOffset, reinterpret_cast<u32*>(g_bounceBuffer), static_cast<i32>(readLen));
        if (res != RomSpiFlashResult::Ok)
        {
            return StatusCode::InputOutputError;
        }

        std::memcpy(currentDst, g_bounceBuffer + lead, copyLen);
        currentOffset += static_cast<u32>(copyLen);
        currentDst += copyLen;
        remaining -= copyLen;
    }

    return Status::ok();
#else
    std::memset(dst, 0xFF, len);
    return Status::ok();
#endif
}

GBX_IRAM_FLASH_FN Status FlashStorage::EraseSector(u32 offset) noexcept
{
    if ((offset % kDefaultFlashSectorBytes) != 0)
    {
        return StatusCode::InvalidArgument;
    }

    if (!IsRangeInPartition(kInternalFlashTotalBytes, offset, kDefaultFlashSectorBytes))
    {
        return StatusCode::OutOfRange;
    }

#if defined(__XTENSA__)
    const CacheSuspendGuard guard(m_useCacheSuspend);
    const RomSpiFlashResult res = esp_rom_spiflash_erase_sector(offset / kDefaultFlashSectorBytes);
    return (res == RomSpiFlashResult::Ok) ? Status::ok() : StatusCode::InputOutputError;
#else
    return Status::ok();
#endif
}

GBX_IRAM_FLASH_FN Status FlashStorage::Write(u32 offset, const u8* src, usize len) noexcept
{
    if (len == 0)
    {
        return Status::ok();
    }

    if (src == nullptr)
    {
        return StatusCode::InvalidArgument;
    }

    if (!IsRangeInPartition(kInternalFlashTotalBytes, offset, len))
    {
        return StatusCode::OutOfRange;
    }

#if defined(__XTENSA__)
    const CacheSuspendGuard guard(m_useCacheSuspend);
    const uintptr_t srcAddr = reinterpret_cast<uintptr_t>(src);
    const bool fastAligned = ((offset & 3) == 0) && ((len & 3) == 0) && ((srcAddr & 3) == 0);

    if (fastAligned)
    {
        const RomSpiFlashResult res = esp_rom_spiflash_write(
            offset, reinterpret_cast<const u32*>(src), static_cast<i32>(len));
        return (res == RomSpiFlashResult::Ok) ? Status::ok() : StatusCode::InputOutputError;
    }

    usize remaining = len;
    u32 currentOffset = offset;
    const u8* currentSrc = src;

    while (remaining > 0)
    {
        const u32 alignedOffset = currentOffset & ~u32{3};
        const u32 lead = currentOffset - alignedOffset;
        const usize avail = sizeof(g_bounceBuffer) - lead;
        const usize copyLen = (remaining < avail) ? remaining : avail;
        const usize writeLen = (lead + copyLen + 3) & ~usize{3};

        // Keep untouched edge bytes at 0xFF so NOR flash bits remain unaltered.
        std::memset(g_bounceBuffer, 0xFF, writeLen);
        std::memcpy(g_bounceBuffer + lead, currentSrc, copyLen);

        const RomSpiFlashResult res =
            esp_rom_spiflash_write(alignedOffset, reinterpret_cast<const u32*>(g_bounceBuffer),
                                   static_cast<i32>(writeLen));
        if (res != RomSpiFlashResult::Ok)
        {
            return StatusCode::InputOutputError;
        }

        currentOffset += static_cast<u32>(copyLen);
        currentSrc += copyLen;
        remaining -= copyLen;
    }

    return Status::ok();
#else
    (void)src;
    return Status::ok();
#endif
}

} // namespace gbx::bootloader::esp32s3
