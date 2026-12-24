#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/MemoryManagement/AppPsramArena.hpp"

namespace gbx::kernel::memory
{

// Static pool of isolated per-owner TLSF arenas with zero heap allocation.
class ArenaManager
{
public:
    static constexpr std::size_t kMaxArenas = 16U;

    ArenaManager() noexcept = default;
    ArenaManager(const ArenaManager&) = delete;
    ArenaManager& operator=(const ArenaManager&) = delete;

    [[nodiscard]] foundation::Expected<AppPsramArena*>
    CreateArena(GbxProcessId ownerId, std::uint8_t* backingBuffer, std::size_t backingBytes,
                std::size_t hardQuotaBytes) noexcept;
    [[nodiscard]] AppPsramArena* FindArena(GbxProcessId ownerId) noexcept;
    [[nodiscard]] const AppPsramArena* FindArena(GbxProcessId ownerId) const noexcept;
    [[nodiscard]] foundation::Status DestroyArena(GbxProcessId ownerId,
                                                  bool zeroizeBacking = true) noexcept;
    void DestroyAllArenas(bool zeroizeBacking = true) noexcept;
    [[nodiscard]] foundation::Status FreeOwnerPointer(GbxProcessId ownerId, void* ptr) noexcept;

    [[nodiscard]] std::size_t ActiveArenaCount() const noexcept;
    [[nodiscard]] std::size_t TotalUsedBytes() const noexcept;

private:
    [[nodiscard]] std::size_t FindSlotIndex(GbxProcessId ownerId) const noexcept;

    std::array<AppPsramArena, kMaxArenas> m_arenas{};
};

} // namespace gbx::kernel::memory
