/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (MemoryManagement)
 * Module: GbxKernelMemory
 * File:   ArenaManager.cpp
 *
 * Implements ArenaManager slot lookup, creation, destruction, and owner-scoped
 * deallocation across the static kMaxArenas array. Zero heap allocation.
 */

#include "gbx/Kernel/MemoryManagement/ArenaManager.hpp"

namespace gbx::kernel::memory
{

std::size_t ArenaManager::FindSlotIndex(GbxProcessId ownerId) const noexcept
{
    if (ownerId == 0U)
    {
        return kMaxArenas;
    }
    for (std::size_t i = 0U; i < kMaxArenas; ++i)
    {
        if (m_arenas[i].IsActive() && m_arenas[i].OwnerId() == ownerId)
        {
            return i;
        }
    }
    return kMaxArenas;
}

foundation::Expected<AppPsramArena*> ArenaManager::CreateArena(GbxProcessId ownerId,
                                                               std::uint8_t* backingBuffer,
                                                               std::size_t backingBytes,
                                                               std::size_t hardQuotaBytes) noexcept
{
    if (ownerId == 0U)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (FindSlotIndex(ownerId) < kMaxArenas)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::AlreadyExists});
    }
    for (AppPsramArena& arena : m_arenas)
    {
        if (!arena.IsActive())
        {
            const foundation::Status status =
                arena.Initialize(ownerId, backingBuffer, backingBytes, hardQuotaBytes);
            if (!status.is_ok())
            {
                return foundation::unexpected(status);
            }
            return &arena;
        }
    }
    return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfMemory});
}

AppPsramArena* ArenaManager::FindArena(GbxProcessId ownerId) noexcept
{
    const std::size_t idx = FindSlotIndex(ownerId);
    return (idx < kMaxArenas) ? &m_arenas[idx] : nullptr;
}

const AppPsramArena* ArenaManager::FindArena(GbxProcessId ownerId) const noexcept
{
    const std::size_t idx = FindSlotIndex(ownerId);
    return (idx < kMaxArenas) ? &m_arenas[idx] : nullptr;
}

foundation::Status ArenaManager::DestroyArena(GbxProcessId ownerId, bool zeroizeBacking) noexcept
{
    AppPsramArena* arena = FindArena(ownerId);
    if (arena == nullptr)
    {
        return foundation::StatusCode::NotFound;
    }
    arena->Teardown(zeroizeBacking);
    return foundation::Status::ok();
}

void ArenaManager::DestroyAllArenas(bool zeroizeBacking) noexcept
{
    for (AppPsramArena& arena : m_arenas)
    {
        if (arena.IsActive())
        {
            arena.Teardown(zeroizeBacking);
        }
    }
}

foundation::Status ArenaManager::FreeOwnerPointer(GbxProcessId ownerId, void* ptr) noexcept
{
    AppPsramArena* arena = FindArena(ownerId);
    if (arena == nullptr)
    {
        return foundation::StatusCode::NotFound;
    }
    return arena->Deallocate(ptr);
}

std::size_t ArenaManager::ActiveArenaCount() const noexcept
{
    std::size_t count = 0U;
    for (const AppPsramArena& arena : m_arenas)
    {
        if (arena.IsActive())
        {
            ++count;
        }
    }
    return count;
}

std::size_t ArenaManager::TotalUsedBytes() const noexcept
{
    std::size_t total = 0U;
    for (const AppPsramArena& arena : m_arenas)
    {
        if (arena.IsActive())
        {
            total += arena.QueryStats().used_bytes;
        }
    }
    return total;
}

} // namespace gbx::kernel::memory
