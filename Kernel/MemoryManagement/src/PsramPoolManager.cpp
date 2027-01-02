/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Memory Management (World0)
 * Module: GbxKernelMemory
 * File:   PsramPoolManager.cpp
 *
 * Contiguous 64 KiB page allocator over the 8 MiB external PSRAM window binding
 * isolated per-process AppPsramArena instances with LRU victim selection.
 */
#include "gbx/Kernel/MemoryManagement/PsramPoolManager.hpp"
#include <cstring>

namespace gbx::kernel::memory
{

PsramPoolManager::PsramPoolManager(ArenaManager& arenaManager) noexcept
    : m_arenaManager(arenaManager)
{
}

foundation::Status PsramPoolManager::Initialize(std::uint8_t* backingBase,
                                                std::size_t backingBytes) noexcept
{
    for (const auto& lease : m_leases)
        if (lease.active || lease.suspended)
            return foundation::StatusCode::InvalidState;
    if (backingBase == nullptr || backingBytes < kPageSizeBytes)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    const std::size_t pages = backingBytes / kPageSizeBytes;
    if (pages == 0U || pages > kMaxPages)
    {
        return foundation::StatusCode::OutOfRange;
    }
    m_backingBase = backingBase;
    m_totalPages = pages;
    m_pageUsed.fill(false);
    m_leases = {};
    m_suspendCount = 0U;
    m_resumeCount = 0U;
    m_initialized = true;
    return foundation::Status::ok();
}

foundation::Status PsramPoolManager::InitializeHardwareWindow() noexcept
{
    return Initialize(reinterpret_cast<std::uint8_t*>(kPsramWindowBase), kPsramWindowBytes);
}

std::size_t PsramPoolManager::PagesForBytes(std::size_t bytes) const noexcept
{
    return (bytes == 0U) ? 0U : (1U + (bytes - 1U) / kPageSizeBytes);
}

std::uint16_t PsramPoolManager::FindContiguousRun(std::size_t pageCount) const noexcept
{
    if (pageCount == 0U || pageCount > m_totalPages)
    {
        return static_cast<std::uint16_t>(kMaxPages);
    }
    std::size_t run = 0U;
    for (std::size_t i = 0U; i < m_totalPages; ++i)
    {
        run = m_pageUsed[i] ? 0U : (run + 1U);
        if (run == pageCount)
        {
            return static_cast<std::uint16_t>(i + 1U - run);
        }
    }
    return static_cast<std::uint16_t>(kMaxPages);
}

std::size_t PsramPoolManager::LargestFreeRunPages() const noexcept
{
    std::size_t best = 0U;
    std::size_t run = 0U;
    for (std::size_t i = 0U; i < m_totalPages; ++i)
    {
        run = m_pageUsed[i] ? 0U : (run + 1U);
        if (run > best)
        {
            best = run;
        }
    }
    return best;
}

void PsramPoolManager::SetPageRun(std::uint16_t firstPage, std::uint16_t pageCount,
                                  bool used) noexcept
{
    const std::size_t end =
        static_cast<std::size_t>(firstPage) + static_cast<std::size_t>(pageCount);
    for (std::size_t i = firstPage; i < end && i < m_totalPages; ++i)
    {
        m_pageUsed[i] = used;
    }
}

std::size_t PsramPoolManager::FindLeaseIndex(GbxProcessId ownerId) const noexcept
{
    if (ownerId == 0U)
    {
        return kMaxLeases;
    }
    for (std::size_t i = 0U; i < kMaxLeases; ++i)
    {
        if ((m_leases[i].active || m_leases[i].suspended) && m_leases[i].ownerId == ownerId)
        {
            return i;
        }
    }
    return kMaxLeases;
}

std::size_t PsramPoolManager::FindLruVictim(GbxProcessId protectedOwnerId) const noexcept
{
    std::size_t victim = kMaxLeases;
    std::uint64_t oldest = 0ULL;
    for (std::size_t i = 0U; i < kMaxLeases; ++i)
    {
        const PsramAllocationLease& lease = m_leases[i];
        if (!lease.active || lease.pinned || lease.ownerId == protectedOwnerId ||
            lease.byteSize != PagesForBytes(lease.hardQuotaBytes) * kPageSizeBytes)
        {
            continue;
        }
        if (victim == kMaxLeases || lease.lastActiveTick < oldest)
        {
            victim = i;
            oldest = lease.lastActiveTick;
        }
    }
    return victim;
}

foundation::Expected<AppPsramArena*>
PsramPoolManager::AllocateProcessArena(GbxProcessId ownerId, std::size_t quotaBytes,
                                       std::uint64_t nowTick, bool pinned,
                                       std::size_t imageBytes) noexcept
{
    if (!m_initialized)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidState});
    }
    if (ownerId == 0U || quotaBytes == 0U)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (FindLeaseIndex(ownerId) < kMaxLeases)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::AlreadyExists});
    }
    // Keep the TLSF allocator and its metadata outside image pages.
    if (imageBytes % kPageSizeBytes || imageBytes > kPsramWindowBytes ||
        quotaBytes > kPsramWindowBytes - imageBytes)
        return foundation::Status{foundation::StatusCode::QuotaExceeded};
    const std::size_t neededPages = PagesForBytes(quotaBytes + imageBytes);
    const std::uint16_t startPage = FindContiguousRun(neededPages);
    if (startPage >= m_totalPages)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfMemory});
    }

    std::size_t freeSlot = kMaxLeases;
    for (std::size_t i = 0U; i < kMaxLeases; ++i)
    {
        if (!m_leases[i].active && !m_leases[i].suspended)
        {
            freeSlot = i;
            break;
        }
    }
    if (freeSlot == kMaxLeases)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::QuotaExceeded});
    }

    std::uint8_t* ptr = m_backingBase + (static_cast<std::size_t>(startPage) * kPageSizeBytes);
    const std::size_t backedBytes = neededPages * kPageSizeBytes;
    const auto arenaRes =
        m_arenaManager.CreateArena(ownerId, ptr + imageBytes, backedBytes - imageBytes, quotaBytes);
    if (!arenaRes.has_value())
    {
        return foundation::unexpected(arenaRes.error());
    }
    SetPageRun(startPage, static_cast<std::uint16_t>(neededPages), true);
    m_leases[freeSlot] =
        PsramAllocationLease{ownerId, startPage,   static_cast<std::uint16_t>(neededPages),
                             ptr,     backedBytes, quotaBytes,
                             nowTick, pinned,      false,
                             true};
    return arenaRes.value();
}

foundation::Status PsramPoolManager::ReleaseProcessArena(GbxProcessId ownerId,
                                                         bool zeroizeBacking) noexcept
{
    const std::size_t idx = FindLeaseIndex(ownerId);
    if (idx == kMaxLeases)
    {
        return foundation::StatusCode::NotFound;
    }
    PsramAllocationLease& lease = m_leases[idx];
    if (lease.active)
    {
        (void)m_arenaManager.DestroyArena(ownerId, zeroizeBacking);
        if (zeroizeBacking)
        {
            const auto prefix =
                lease.byteSize - PagesForBytes(lease.hardQuotaBytes) * kPageSizeBytes;
            if (prefix)
                std::memset(lease.basePointer, 0, prefix);
        }
        SetPageRun(lease.firstPage, lease.pageCount, false);
    }
    lease = PsramAllocationLease{};
    return foundation::Status::ok();
}

void PsramPoolManager::TouchProcess(GbxProcessId ownerId, std::uint64_t nowTick) noexcept
{
    if (const std::size_t idx = FindLeaseIndex(ownerId); idx < kMaxLeases)
    {
        m_leases[idx].lastActiveTick = nowTick;
    }
}

void PsramPoolManager::SetProcessPinned(GbxProcessId ownerId, bool pinned) noexcept
{
    if (const std::size_t idx = FindLeaseIndex(ownerId); idx < kMaxLeases)
    {
        m_leases[idx].pinned = pinned;
    }
}

const PsramAllocationLease* PsramPoolManager::FindLease(GbxProcessId ownerId) const noexcept
{
    const std::size_t idx = FindLeaseIndex(ownerId);
    return (idx < kMaxLeases) ? &m_leases[idx] : nullptr;
}

PsramPoolStats PsramPoolManager::Stats() const noexcept
{
    PsramPoolStats stats{};
    stats.totalPages = m_totalPages;
    stats.suspendCount = m_suspendCount;
    stats.resumeCount = m_resumeCount;
    for (std::size_t i = 0U; i < m_totalPages; ++i)
    {
        if (m_pageUsed[i])
        {
            ++stats.usedPages;
        }
    }
    stats.freePages = m_totalPages - stats.usedPages;
    for (const PsramAllocationLease& lease : m_leases)
    {
        if (lease.active)
        {
            ++stats.activeProcesses;
        }
    }
    return stats;
}

} // namespace gbx::kernel::memory
