#pragma once

#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Synchronization.hpp"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/MemoryManagement/MemoryQuotaTracker.hpp"
#include "gbx/MemoryManagement/TlsfAllocator.hpp"

namespace gbx::kernel::memory
{

// Owner-isolated TLSF arena with hard quota enforcement and O(1) teardown/zeroization.
class AppPsramArena
{
public:
    AppPsramArena() noexcept = default;
    AppPsramArena(const AppPsramArena&) = delete;
    AppPsramArena& operator=(const AppPsramArena&) = delete;

    [[nodiscard]] foundation::Status Initialize(GbxProcessId ownerId, std::uint8_t* backingBuffer,
                                                std::size_t backingBytes,
                                                std::size_t hardQuotaBytes) noexcept;

    [[nodiscard]] void*
    Allocate(std::size_t bytes,
             std::size_t alignment = gbx::memory::TlsfAllocator::kMinimumAlignment) noexcept;
    [[nodiscard]] foundation::Status Deallocate(void* ptr) noexcept;
    [[nodiscard]] bool OwnsPointer(const void* ptr) const noexcept;
    [[nodiscard]] foundation::Status VerifyIntegrity() const noexcept;

    void Teardown(bool zeroizeBacking = true) noexcept;

    [[nodiscard]] bool IsActive() const noexcept;
    [[nodiscard]] GbxProcessId OwnerId() const noexcept;
    [[nodiscard]] GbxHeapStats QueryStats() const noexcept;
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
