/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (MemoryManagement)
 * Module: GbxKernelMemory
 * File:   AppPsramArena.hpp
 *
 * Declares AppPsramArena, an owner-isolated TLSF allocator arena enforcing
 * hard memory quotas, pointer-ownership checks, and O(1) teardown/zeroization.
 * Guarded by an internal SpinLock; zero implicit heap allocation.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/MemoryManagement/MemoryQuotaTracker.hpp"
#include "gbx/MemoryManagement/TlsfAllocator.hpp"

namespace gbx::kernel::memory
{

/// Owner-isolated TLSF arena with hard quota enforcement and O(1) teardown/zeroization.
class AppPsramArena
{
public:
    AppPsramArena() noexcept = default;
    AppPsramArena(const AppPsramArena&) = delete;
    AppPsramArena& operator=(const AppPsramArena&) = delete;

    /// Binds this arena to ownerId over backingBuffer with hardQuotaBytes enforcement.
    [[nodiscard]] foundation::Status Initialize(GbxProcessId ownerId, std::uint8_t* backingBuffer,
                                                std::size_t backingBytes,
                                                std::size_t hardQuotaBytes) noexcept;

    [[nodiscard]] foundation::Status Restore(std::span<const std::uint8_t> bytes,
                                             std::uint32_t used) noexcept;
    /// Allocates aligned memory from the owner's TLSF pool, charging its quota tracker.
    [[nodiscard]] void*
    Allocate(std::size_t bytes,
             std::size_t alignment = gbx::memory::TlsfAllocator::kMinimumAlignment) noexcept;
    /// Frees ptr only if it lies within this arena's backing buffer.
    [[nodiscard]] foundation::Status Deallocate(void* ptr) noexcept;
    /// Returns true if ptr belongs to this active arena's usable region.
    [[nodiscard]] bool OwnsPointer(const void* ptr) const noexcept;
    /// Runs internal TLSF free-list and boundary-tag integrity checks.
    [[nodiscard]] foundation::Status VerifyIntegrity() const noexcept;

    /// Revokes all allocations, resets quota state, and optionally zeroizes backing memory.
    void Teardown(bool zeroizeBacking = true) noexcept;

    /// Returns true while the arena is initialized and bound to an owner.
    [[nodiscard]] bool IsActive() const noexcept;
    /// Returns the owning process ID, or 0 when inactive.
    [[nodiscard]] GbxProcessId OwnerId() const noexcept;
    /// Returns a snapshot of the underlying TLSF allocator statistics.
    [[nodiscard]] GbxHeapStats QueryStats() const noexcept;
    /// Evaluates current quota pressure level (normal, warning, critical).
    [[nodiscard]] GbxMemoryPressureLevel PressureLevel() const noexcept;

private:
    [[nodiscard]] bool OwnsPointerLocked(const void* ptr) const noexcept;

    mutable foundation::SpinLock m_lock{};
    gbx::memory::TlsfAllocator m_allocator{};
    MemoryQuotaTracker m_quota{};
    std::uint8_t* m_backingBuffer{nullptr};
    std::size_t m_backingBytes{0U};
    GbxProcessId m_ownerId{0U};
    bool m_active{false};
};

} // namespace gbx::kernel::memory
