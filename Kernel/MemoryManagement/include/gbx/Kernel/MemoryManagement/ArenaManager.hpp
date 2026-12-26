/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (MemoryManagement)
 * Module: GbxKernelMemory
 * File:   ArenaManager.hpp
 *
 * Declares ArenaManager, a static fixed-capacity registry of isolated per-owner
 * AppPsramArena instances. Zero heap allocation; bounded slot count (kMaxArenas).
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/MemoryManagement/AppPsramArena.hpp"

namespace gbx::kernel::memory
{

/// Static pool of isolated per-owner TLSF arenas with zero heap allocation.
class ArenaManager
{
public:
    static constexpr std::size_t kMaxArenas = 16U;

    ArenaManager() noexcept = default;
    ArenaManager(const ArenaManager&) = delete;
    ArenaManager& operator=(const ArenaManager&) = delete;

    /// Claims a free slot and initializes an isolated arena for ownerId.
    [[nodiscard]] foundation::Expected<AppPsramArena*>
    CreateArena(GbxProcessId ownerId, std::uint8_t* backingBuffer, std::size_t backingBytes,
                std::size_t hardQuotaBytes) noexcept;
    /// Returns the arena bound to ownerId, or nullptr if not found.
    [[nodiscard]] AppPsramArena* FindArena(GbxProcessId ownerId) noexcept;
    /// Returns a const pointer to the arena bound to ownerId, or nullptr.
    [[nodiscard]] const AppPsramArena* FindArena(GbxProcessId ownerId) const noexcept;
    /// Tears down the arena belonging to ownerId and optionally zeroizes its buffer.
    [[nodiscard]] foundation::Status DestroyArena(GbxProcessId ownerId,
                                                  bool zeroizeBacking = true) noexcept;
    /// Tears down every active arena in the registry.
    void DestroyAllArenas(bool zeroizeBacking = true) noexcept;
    /// Frees ptr strictly within ownerId's arena, preventing cross-owner frees.
    [[nodiscard]] foundation::Status FreeOwnerPointer(GbxProcessId ownerId, void* ptr) noexcept;

    /// Returns the count of currently active arenas.
    [[nodiscard]] std::size_t ActiveArenaCount() const noexcept;
    /// Returns the sum of used_bytes across all active arenas.
    [[nodiscard]] std::size_t TotalUsedBytes() const noexcept;

private:
    [[nodiscard]] std::size_t FindSlotIndex(GbxProcessId ownerId) const noexcept;

    std::array<AppPsramArena, kMaxArenas> m_arenas{};
};

} // namespace gbx::kernel::memory
