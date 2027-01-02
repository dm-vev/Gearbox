/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (MemoryManagement)
 * Module: GbxKernelMemory
 * File:   AppPsramArena.cpp
 *
 * Implements AppPsramArena lifecycle, SpinLock-protected TLSF allocation/free,
 * quota charging, pointer ownership validation, and volatile zeroization.
 */

#include "gbx/Kernel/MemoryManagement/AppPsramArena.hpp"

#include "gbx/MemoryManagement/TlsfBitMath.hpp"

namespace gbx::kernel::memory
{

namespace
{

void VolatileZeroMemory(std::uint8_t* dst, std::size_t bytes) noexcept
{
    // Volatile writes prevent dead-store elimination during security zeroization.
    volatile std::uint8_t* vptr = dst;
    for (std::size_t i = 0U; i < bytes; ++i)
    {
        vptr[i] = 0U;
    }
}

} // namespace

foundation::Status AppPsramArena::Initialize(GbxProcessId ownerId, std::uint8_t* backingBuffer,
                                             std::size_t backingBytes,
                                             std::size_t hardQuotaBytes) noexcept
{
    foundation::ScopedLock guard(m_lock);
    if (m_active)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (ownerId == 0U || backingBuffer == nullptr || backingBytes == 0U || hardQuotaBytes == 0U ||
        hardQuotaBytes > backingBytes)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (const foundation::Status st =
            m_allocator.initialize(backingBuffer, backingBytes, hardQuotaBytes);
        !st.is_ok())
    {
        return st;
    }
    if (const foundation::Status st = m_quota.Configure(0U, hardQuotaBytes); !st.is_ok())
    {
        m_allocator.revoke_all();
        return st;
    }
    m_backingBuffer = backingBuffer;
    m_backingBytes = backingBytes;
    m_ownerId = ownerId;
    m_active = true;
    return foundation::Status::ok();
}

foundation::Status AppPsramArena::Restore(std::span<const std::uint8_t> bytes,
                                          std::uint32_t used) noexcept
{
    foundation::ScopedLock guard(m_lock);
    if (!m_active || bytes.size() != m_backingBytes || m_quota.UsedBytes())
        return foundation::StatusCode::InvalidState;
    if (auto st = m_allocator.RestorePool(m_backingBuffer, bytes, used); !st)
        return st;
    return used ? m_quota.TryCharge(used) : foundation::Status::ok();
}

void* AppPsramArena::Allocate(std::size_t bytes, std::size_t alignment) noexcept
{
    foundation::ScopedLock guard(m_lock);
    if (!m_active)
    {
        return nullptr;
    }
    const std::uint32_t usedBefore = m_allocator.stats().used_bytes;
    void* ptr = m_allocator.allocate(bytes, alignment);
    if (ptr == nullptr)
    {
        return nullptr;
    }
    const std::uint32_t usedAfter = m_allocator.stats().used_bytes;
    if (usedAfter > usedBefore && !m_quota.TryCharge(usedAfter - usedBefore).is_ok())
    {
        if (m_allocator.deallocate(ptr).is_ok())
        {
            return nullptr;
        }
        return nullptr;
    }
    return ptr;
}

foundation::Status AppPsramArena::Deallocate(void* ptr) noexcept
{
    foundation::ScopedLock guard(m_lock);
    if (!m_active)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (!OwnsPointerLocked(ptr))
    {
        return foundation::StatusCode::AccessDenied;
    }
    const std::uint32_t usedBefore = m_allocator.stats().used_bytes;
    const foundation::Status status = m_allocator.deallocate(ptr);
    if (status.is_ok())
    {
        const std::uint32_t usedAfter = m_allocator.stats().used_bytes;
        if (usedBefore > usedAfter)
        {
            m_quota.Release(usedBefore - usedAfter);
        }
    }
    return status;
}

bool AppPsramArena::OwnsPointerLocked(const void* ptr) const noexcept
{
    if (!m_active || ptr == nullptr || m_backingBuffer == nullptr)
    {
        return false;
    }
    constexpr std::size_t kMinHeaderBytes = sizeof(void*) + sizeof(std::size_t);
    const auto base = reinterpret_cast<std::uintptr_t>(m_backingBuffer);
    const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
    if (addr < base)
    {
        return false;
    }
    const auto offset = static_cast<std::size_t>(addr - base);
    return offset >= kMinHeaderBytes && offset < m_backingBytes;
}

bool AppPsramArena::OwnsPointer(const void* ptr) const noexcept
{
    foundation::ScopedLock guard(m_lock);
    return OwnsPointerLocked(ptr);
}

foundation::Status AppPsramArena::VerifyIntegrity() const noexcept
{
    foundation::ScopedLock guard(m_lock);
    if (!m_active)
    {
        return foundation::StatusCode::InvalidState;
    }
    return m_allocator.verify_integrity();
}

void AppPsramArena::Teardown(bool zeroizeBacking) noexcept
{
    foundation::ScopedLock guard(m_lock);
    if (!m_active)
    {
        return;
    }
    m_allocator.revoke_all();
    m_quota.Reset();
    if (zeroizeBacking && m_backingBuffer != nullptr && m_backingBytes > 0U)
    {
        VolatileZeroMemory(m_backingBuffer, m_backingBytes);
    }
    m_backingBuffer = nullptr;
    m_backingBytes = 0U;
    m_ownerId = 0U;
    m_active = false;
}

bool AppPsramArena::IsActive() const noexcept
{
    foundation::ScopedLock guard(m_lock);
    return m_active;
}

GbxProcessId AppPsramArena::OwnerId() const noexcept
{
    foundation::ScopedLock guard(m_lock);
    return m_ownerId;
}

GbxHeapStats AppPsramArena::QueryStats() const noexcept
{
    foundation::ScopedLock guard(m_lock);
    return m_allocator.stats();
}

GbxMemoryPressureLevel AppPsramArena::PressureLevel() const noexcept
{
    foundation::ScopedLock guard(m_lock);
    return m_quota.EvaluatePressure();
}

} // namespace gbx::kernel::memory
