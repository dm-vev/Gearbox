/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3WifiOsiPool.cpp
 *
 * Two-tier DRAM DMA and PSRAM control memory allocator for the Wi-Fi radio OSI shim.
 */

#include "gbx/Hardware/Realizations/Esp32S3WifiOsiPool.hpp"

#include <cstring>

namespace gbx::hardware::realizations
{

foundation::Status
Esp32S3WifiOsiPool::AttachBacking(std::span<std::uint8_t> dramDmaSpan,
                                  std::span<std::uint8_t> psramControlSpan) noexcept
{
    if (dramDmaSpan.size() < kDramDmaSlotBytes && psramControlSpan.size() < kPsramBlockBytes)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    m_dramSpan = dramDmaSpan;
    m_psramSpan = psramControlSpan;
    const std::size_t rawDram = dramDmaSpan.size() / kDramDmaSlotBytes;
    m_dramSlotCount = (rawDram > kMaxDramSlots) ? kMaxDramSlots : rawDram;
    const std::size_t rawPsram = psramControlSpan.size() / kPsramBlockBytes;
    m_psramBlockCount = (rawPsram > kMaxPsramBlocks) ? kMaxPsramBlocks : rawPsram;
    m_dramSlotUsedBytes.fill(0U);
    m_psramMeta.fill(PsramBlockMeta{});
    m_dramUsedSlots = 0U;
    m_psramUsedBlocks = 0U;
    m_activeBytes = 0U;
    m_allocFailures = 0U;
    return foundation::StatusCode::Ok;
}

void* Esp32S3WifiOsiPool::AllocDramSlot(std::size_t sizeBytes) noexcept
{
    if (sizeBytes == 0U || sizeBytes > kDramDmaSlotBytes)
    {
        return nullptr;
    }
    for (std::size_t i = 0U; i < m_dramSlotCount; ++i)
    {
        if (m_dramSlotUsedBytes[i] == 0U)
        {
            m_dramSlotUsedBytes[i] = static_cast<std::uint16_t>(sizeBytes);
            ++m_dramUsedSlots;
            m_activeBytes += sizeBytes;
            std::uint8_t* ptr = m_dramSpan.data() + (i * kDramDmaSlotBytes);
            std::memset(ptr, 0, sizeBytes);
            return ptr;
        }
    }
    return nullptr;
}

void* Esp32S3WifiOsiPool::AllocPsramRun(std::size_t sizeBytes) noexcept
{
    if (sizeBytes == 0U || m_psramBlockCount == 0U)
    {
        return nullptr;
    }
    const std::size_t needed = (sizeBytes + kPsramBlockBytes - 1U) / kPsramBlockBytes;
    if (needed > m_psramBlockCount || sizeBytes > 0xFFFFU)
    {
        return nullptr;
    }
    std::size_t run = 0U;
    for (std::size_t i = 0U; i < m_psramBlockCount; ++i)
    {
        run = m_psramMeta[i].occupied ? 0U : (run + 1U);
        if (run != needed)
        {
            continue;
        }
        const std::size_t start = i + 1U - needed;
        for (std::size_t k = 0U; k < needed; ++k)
        {
            m_psramMeta[start + k] = PsramBlockMeta{
                k == 0U ? static_cast<std::uint16_t>(needed) : std::uint16_t{0U},
                k == 0U ? static_cast<std::uint16_t>(sizeBytes) : std::uint16_t{0U},
                true,
            };
        }
        m_psramUsedBlocks += needed;
        m_activeBytes += sizeBytes;
        std::uint8_t* ptr = m_psramSpan.data() + (start * kPsramBlockBytes);
        std::memset(ptr, 0, sizeBytes);
        return ptr;
    }
    return nullptr;
}

std::size_t Esp32S3WifiOsiPool::FindDramSlot(const void* pointer) const noexcept
{
    if (pointer == nullptr || m_dramSlotCount == 0U)
    {
        return kMaxDramSlots;
    }
    const auto* bp = static_cast<const std::uint8_t*>(pointer);
    const std::uint8_t* base = m_dramSpan.data();
    const std::size_t limit = m_dramSlotCount * kDramDmaSlotBytes;
    if (bp < base || bp >= (base + limit))
    {
        return kMaxDramSlots;
    }
    const std::size_t off = static_cast<std::size_t>(bp - base);
    return (off % kDramDmaSlotBytes == 0U) ? (off / kDramDmaSlotBytes) : kMaxDramSlots;
}

std::size_t Esp32S3WifiOsiPool::FindPsramBlock(const void* pointer) const noexcept
{
    if (pointer == nullptr || m_psramBlockCount == 0U)
    {
        return kMaxPsramBlocks;
    }
    const auto* bp = static_cast<const std::uint8_t*>(pointer);
    const std::uint8_t* base = m_psramSpan.data();
    const std::size_t limit = m_psramBlockCount * kPsramBlockBytes;
    if (bp < base || bp >= (base + limit))
    {
        return kMaxPsramBlocks;
    }
    const std::size_t off = static_cast<std::size_t>(bp - base);
    if (off % kPsramBlockBytes != 0U)
    {
        return kMaxPsramBlocks;
    }
    const std::size_t idx = off / kPsramBlockBytes;
    return (m_psramMeta[idx].occupied && m_psramMeta[idx].runBlocks > 0U) ? idx : kMaxPsramBlocks;
}

foundation::Expected<void*> Esp32S3WifiOsiPool::Allocate(std::size_t sizeBytes,
                                                         WifiOsiPoolRegion preferred) noexcept
{
    if (sizeBytes == 0U)
    {
        ++m_allocFailures;
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    void* ptr = (preferred == WifiOsiPoolRegion::DramDma) ? AllocDramSlot(sizeBytes)
                                                          : AllocPsramRun(sizeBytes);
    if (ptr == nullptr && preferred == WifiOsiPoolRegion::PsramControl)
    {
        ptr = AllocDramSlot(sizeBytes);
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
    const std::size_t dramIdx = FindDramSlot(pointer);
    if (dramIdx < m_dramSlotCount)
    {
        if (m_dramSlotUsedBytes[dramIdx] == 0U)
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::InvalidArgument});
        }
        if (newSizeBytes <= kDramDmaSlotBytes)
        {
            m_activeBytes = (m_activeBytes - m_dramSlotUsedBytes[dramIdx]) + newSizeBytes;
            m_dramSlotUsedBytes[dramIdx] = static_cast<std::uint16_t>(newSizeBytes);
            return pointer;
        }
        auto fresh = Allocate(newSizeBytes, WifiOsiPoolRegion::PsramControl);
        if (!fresh.has_value())
        {
            return fresh;
        }
        std::memcpy(*fresh, pointer, m_dramSlotUsedBytes[dramIdx]);
        static_cast<void>(Free(pointer));
        return fresh;
    }

    const std::size_t psramIdx = FindPsramBlock(pointer);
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
    const std::size_t dramIdx = FindDramSlot(pointer);
    if (dramIdx < m_dramSlotCount)
    {
        if (m_dramSlotUsedBytes[dramIdx] == 0U)
        {
            return foundation::StatusCode::DoubleFree;
        }
        m_activeBytes -= m_dramSlotUsedBytes[dramIdx];
        m_dramSlotUsedBytes[dramIdx] = 0U;
        --m_dramUsedSlots;
        return foundation::StatusCode::Ok;
    }
    const std::size_t psramIdx = FindPsramBlock(pointer);
    if (psramIdx < m_psramBlockCount)
    {
        const std::size_t run = m_psramMeta[psramIdx].runBlocks;
        m_activeBytes -= m_psramMeta[psramIdx].requestedBytes;
        for (std::size_t k = 0U; k < run && (psramIdx + k) < m_psramBlockCount; ++k)
        {
            m_psramMeta[psramIdx + k] = PsramBlockMeta{};
        }
        m_psramUsedBlocks -= run;
        return foundation::StatusCode::Ok;
    }
    return foundation::StatusCode::InvalidArgument;
}

bool Esp32S3WifiOsiPool::OwnsPointer(const void* pointer) const noexcept
{
    return FindDramSlot(pointer) < m_dramSlotCount || FindPsramBlock(pointer) < m_psramBlockCount;
}

WifiOsiPoolStats Esp32S3WifiOsiPool::Stats() const noexcept
{
    return WifiOsiPoolStats{m_dramSlotCount,   m_dramUsedSlots, m_psramBlockCount,
                            m_psramUsedBlocks, m_activeBytes,   m_allocFailures};
}

} // namespace gbx::hardware::realizations
