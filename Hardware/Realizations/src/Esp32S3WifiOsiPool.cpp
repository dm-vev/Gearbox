/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3WifiOsiPool.cpp
 *
 * Two-tier DRAM DMA (64 B block runs) and PSRAM control (256 B block runs)
 * allocator for the ESP32-S3 Wi-Fi radio OSI shim (zero heap).
 */

#include "gbx/Hardware/Realizations/Esp32S3WifiOsiPool.hpp"

#include <cstring>

namespace gbx::hardware::realizations
{

foundation::Status
Esp32S3WifiOsiPool::AttachBacking(std::span<std::uint8_t> dramDmaSpan,
                                  std::span<std::uint8_t> psramControlSpan) noexcept
{
    if (dramDmaSpan.size() < kDramBlockBytes && psramControlSpan.size() < kPsramBlockBytes)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_dramSpan = dramDmaSpan;
    m_psramSpan = psramControlSpan;
    const std::size_t rawDram = dramDmaSpan.size() / kDramBlockBytes;
    m_dramBlockCount = (rawDram > kMaxDramBlocks) ? kMaxDramBlocks : rawDram;
    const std::size_t rawPsram = psramControlSpan.size() / kPsramBlockBytes;
    m_psramBlockCount = (rawPsram > kMaxPsramBlocks) ? kMaxPsramBlocks : rawPsram;
    m_dramMeta.fill(BlockMeta{});
    m_psramMeta.fill(BlockMeta{});
    m_dramUsedBlocks = 0U;
    m_dramUsedAllocs = 0U;
    m_psramUsedBlocks = 0U;
    m_activeBytes = 0U;
    m_allocFailures = 0U;
    return foundation::StatusCode::Ok;
}

void* Esp32S3WifiOsiPool::AllocBlockRun(std::span<std::uint8_t> baseSpan, std::span<BlockMeta> meta,
                                        std::size_t blockBytes, std::size_t sizeBytes,
                                        std::size_t& usedBlocks, std::size_t& activeBytes) noexcept
{
    const std::size_t count = meta.size();
    if (sizeBytes == 0U || count == 0U || sizeBytes > 0xFFFFU)
    {
        return nullptr;
    }
    const std::size_t needed = (sizeBytes + blockBytes - 1U) / blockBytes;
    if (needed > count)
    {
        return nullptr;
    }
    std::size_t run = 0U;
    for (std::size_t i = 0U; i < count; ++i)
    {
        run = meta[i].occupied ? 0U : (run + 1U);
        if (run != needed)
        {
            continue;
        }
        const std::size_t start = i + 1U - needed;
        for (std::size_t k = 0U; k < needed; ++k)
        {
            meta[start + k] = BlockMeta{
                k == 0U ? static_cast<std::uint16_t>(needed) : std::uint16_t{0U},
                k == 0U ? static_cast<std::uint16_t>(sizeBytes) : std::uint16_t{0U},
                true,
            };
        }
        usedBlocks += needed;
        activeBytes += sizeBytes;
        std::uint8_t* ptr = baseSpan.data() + (start * blockBytes);
        std::memset(ptr, 0, sizeBytes);
        return ptr;
    }
    return nullptr;
}

std::size_t Esp32S3WifiOsiPool::FindBlockRun(std::span<std::uint8_t> baseSpan,
                                             std::span<const BlockMeta> meta,
                                             std::size_t blockBytes, const void* pointer) noexcept
{
    const std::size_t count = meta.size();
    if (pointer == nullptr || count == 0U)
    {
        return count;
    }
    const auto* bp = static_cast<const std::uint8_t*>(pointer);
    const std::uint8_t* base = baseSpan.data();
    const std::size_t limit = count * blockBytes;
    if (bp < base || bp >= (base + limit))
    {
        return count;
    }
    const std::size_t off = static_cast<std::size_t>(bp - base);
    if (off % blockBytes != 0U)
    {
        return count;
    }
    const std::size_t idx = off / blockBytes;
    return (meta[idx].occupied && meta[idx].runBlocks > 0U) ? idx : count;
}

foundation::Expected<void*> Esp32S3WifiOsiPool::Allocate(std::size_t sizeBytes,
                                                         WifiOsiPoolRegion preferred) noexcept
{
    if (sizeBytes == 0U)
    {
        ++m_allocFailures;
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::span<BlockMeta> dramMeta{m_dramMeta.data(), m_dramBlockCount};
    const std::span<BlockMeta> psramMeta{m_psramMeta.data(), m_psramBlockCount};
    void* ptr = nullptr;
    if (preferred == WifiOsiPoolRegion::DramDma)
    {
        ptr = AllocBlockRun(m_dramSpan, dramMeta, kDramBlockBytes, sizeBytes, m_dramUsedBlocks,
                            m_activeBytes);
        if (ptr != nullptr)
        {
            ++m_dramUsedAllocs;
        }
    }
    else
    {
        ptr = AllocBlockRun(m_psramSpan, psramMeta, kPsramBlockBytes, sizeBytes, m_psramUsedBlocks,
                            m_activeBytes);
        if (ptr == nullptr)
        {
            ptr = AllocBlockRun(m_dramSpan, dramMeta, kDramBlockBytes, sizeBytes, m_dramUsedBlocks,
                                m_activeBytes);
            if (ptr != nullptr)
            {
                ++m_dramUsedAllocs;
            }
        }
    }
    if (ptr == nullptr)
    {
        ++m_allocFailures;
        return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfMemory});
    }
    return ptr;
}

foundation::Expected<void*> Esp32S3WifiOsiPool::Reallocate(void* pointer,
                                                           std::size_t newSizeBytes) noexcept
{
    if (pointer == nullptr)
    {
        return Allocate(newSizeBytes, WifiOsiPoolRegion::PsramControl);
    }
    if (newSizeBytes == 0U)
    {
        if (const auto st = Free(pointer); !st.is_ok())
        {
            return foundation::unexpected(st);
        }
        return static_cast<void*>(nullptr);
    }
    const std::span<const BlockMeta> dramMeta{m_dramMeta.data(), m_dramBlockCount};
    const std::size_t dramIdx = FindBlockRun(m_dramSpan, dramMeta, kDramBlockBytes, pointer);
    if (dramIdx < m_dramBlockCount)
    {
        const std::size_t oldBytes = m_dramMeta[dramIdx].requestedBytes;
        const std::size_t capBytes =
            static_cast<std::size_t>(m_dramMeta[dramIdx].runBlocks) * kDramBlockBytes;
        if (newSizeBytes <= capBytes)
        {
            m_activeBytes = (m_activeBytes - oldBytes) + newSizeBytes;
            m_dramMeta[dramIdx].requestedBytes = static_cast<std::uint16_t>(newSizeBytes);
            return pointer;
        }
        auto fresh = Allocate(newSizeBytes, WifiOsiPoolRegion::DramDma);
        if (!fresh.has_value())
        {
            return fresh;
        }
        std::memcpy(*fresh, pointer, oldBytes);
        static_cast<void>(Free(pointer));
        return fresh;
    }

    const std::span<const BlockMeta> psramMeta{m_psramMeta.data(), m_psramBlockCount};
    const std::size_t psramIdx = FindBlockRun(m_psramSpan, psramMeta, kPsramBlockBytes, pointer);
    if (psramIdx >= m_psramBlockCount)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    const std::size_t oldBytes = m_psramMeta[psramIdx].requestedBytes;
    const std::size_t capBytes =
        static_cast<std::size_t>(m_psramMeta[psramIdx].runBlocks) * kPsramBlockBytes;
    if (newSizeBytes <= capBytes)
    {
        m_activeBytes = (m_activeBytes - oldBytes) + newSizeBytes;
        m_psramMeta[psramIdx].requestedBytes = static_cast<std::uint16_t>(newSizeBytes);
        return pointer;
    }
    auto fresh = Allocate(newSizeBytes, WifiOsiPoolRegion::PsramControl);
    if (!fresh.has_value())
    {
        return fresh;
    }
    std::memcpy(*fresh, pointer, oldBytes);
    static_cast<void>(Free(pointer));
    return fresh;
}

foundation::Status Esp32S3WifiOsiPool::Free(void* pointer) noexcept
{
    if (pointer == nullptr)
    {
        return foundation::StatusCode::Ok;
    }
    const std::span<const BlockMeta> dramMetaC{m_dramMeta.data(), m_dramBlockCount};
    const std::size_t dramIdx = FindBlockRun(m_dramSpan, dramMetaC, kDramBlockBytes, pointer);
    if (dramIdx < m_dramBlockCount)
    {
        const std::size_t run = m_dramMeta[dramIdx].runBlocks;
        m_activeBytes -= m_dramMeta[dramIdx].requestedBytes;
        for (std::size_t k = 0U; k < run && (dramIdx + k) < m_dramBlockCount; ++k)
        {
            m_dramMeta[dramIdx + k] = BlockMeta{};
        }
        m_dramUsedBlocks -= run;
        if (m_dramUsedAllocs > 0U)
        {
            --m_dramUsedAllocs;
        }
        return foundation::StatusCode::Ok;
    }
    const std::span<const BlockMeta> psramMetaC{m_psramMeta.data(), m_psramBlockCount};
    const std::size_t psramIdx = FindBlockRun(m_psramSpan, psramMetaC, kPsramBlockBytes, pointer);
    if (psramIdx < m_psramBlockCount)
    {
        const std::size_t run = m_psramMeta[psramIdx].runBlocks;
        m_activeBytes -= m_psramMeta[psramIdx].requestedBytes;
        for (std::size_t k = 0U; k < run && (psramIdx + k) < m_psramBlockCount; ++k)
        {
            m_psramMeta[psramIdx + k] = BlockMeta{};
        }
        m_psramUsedBlocks -= run;
        return foundation::StatusCode::Ok;
    }
    return foundation::StatusCode::InvalidArgument;
}

bool Esp32S3WifiOsiPool::OwnsPointer(const void* pointer) const noexcept
{
    const std::span<const BlockMeta> dramMetaC{m_dramMeta.data(), m_dramBlockCount};
    const std::span<const BlockMeta> psramMetaC{m_psramMeta.data(), m_psramBlockCount};
    return FindBlockRun(m_dramSpan, dramMetaC, kDramBlockBytes, pointer) < m_dramBlockCount ||
           FindBlockRun(m_psramSpan, psramMetaC, kPsramBlockBytes, pointer) < m_psramBlockCount;
}

WifiOsiPoolStats Esp32S3WifiOsiPool::Stats() const noexcept
{
    return WifiOsiPoolStats{m_dramBlockCount,  m_dramUsedAllocs, m_psramBlockCount,
                            m_psramUsedBlocks, m_activeBytes,    m_allocFailures};
}

} // namespace gbx::hardware::realizations
