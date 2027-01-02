/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel Memory Management (World0)
 * Module: GbxKernelMemory
 * File:   PsramPoolManager.hpp
 *
 * Linear 8 MiB external PSRAM window allocator (64 KiB pages) binding per-app
 * TLSF arenas with CRC-32 sealed OOM LRU suspend/resume to /sd/sys/state/<id>.bin.
 */
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Abi/Core/Handles.h"
#include "gbx/Kernel/MemoryManagement/ArenaManager.hpp"

namespace gbx::kernel::memory
{

// Injectable persistence callbacks used for OOM LRU suspend/resume to `/sd/sys/state/<id>.bin`.
struct StateSnapshotCallbacks
{
    void* context{nullptr};
    foundation::Status (*writeSnapshot)(void* ctx, std::string_view path,
                                        std::span<const std::uint8_t> data) noexcept {nullptr};
    foundation::Expected<std::size_t> (*readSnapshot)(void* ctx, std::string_view path,
                                                      std::span<std::uint8_t> outBuffer) noexcept {
        nullptr};
};

struct PsramAllocationLease
{
    GbxProcessId ownerId{0U};
    std::uint16_t firstPage{0U};
    std::uint16_t pageCount{0U};
    std::uint8_t* basePointer{nullptr};
    std::size_t byteSize{0U};
    std::size_t hardQuotaBytes{0U};
    std::uint64_t lastActiveTick{0ULL};
    bool pinned{false};
    bool suspended{false};
    bool active{false};
};

struct PsramPoolStats
{
    std::size_t totalPages{0U};
    std::size_t usedPages{0U};
    std::size_t freePages{0U};
    std::size_t activeProcesses{0U};
    std::uint32_t suspendCount{0U};
    std::uint32_t resumeCount{0U};
};

// Manages the linear 8 MiB ESP32-S3 OPI PSRAM window (0x3C800000..0x3CFFFFFF, 128 x 64 KB)
// or a host-backed buffer, binding per-process AppPsramArena instances via ArenaManager with
// CRC-32 sealed OOM LRU suspend-to-`/sd/sys/state/<id>.bin` and resume.
class PsramPoolManager
{
public:
    static constexpr std::uintptr_t kPsramWindowBase = 0x3C800000U;
    static constexpr std::size_t kPsramWindowBytes = 8U * 1024U * 1024U;
    static constexpr std::size_t kPageSizeBytes = 65536U;
    static constexpr std::size_t kMaxPages = kPsramWindowBytes / kPageSizeBytes;
    static constexpr std::size_t kMaxLeases = ArenaManager::kMaxArenas;
    static constexpr std::uint32_t kSnapshotMagic = 0x53504247U; // "GBPS"
    static constexpr std::uint32_t kSnapshotSchemaVersion = 1U;

    explicit PsramPoolManager(ArenaManager& arenaManager) noexcept;

    [[nodiscard]] foundation::Status Initialize(std::uint8_t* backingBase,
                                                std::size_t backingBytes) noexcept;
    [[nodiscard]] foundation::Status InitializeHardwareWindow() noexcept;

    [[nodiscard]] foundation::Expected<AppPsramArena*>
    AllocateProcessArena(GbxProcessId ownerId, std::size_t quotaBytes, std::uint64_t nowTick,
                         bool pinned = false, std::size_t imageBytes = 0U) noexcept;

    [[nodiscard]] foundation::Status ReleaseProcessArena(GbxProcessId ownerId,
                                                         bool zeroizeBacking = true) noexcept;

    void TouchProcess(GbxProcessId ownerId, std::uint64_t nowTick) noexcept;
    void SetProcessPinned(GbxProcessId ownerId, bool pinned) noexcept;

    [[nodiscard]] foundation::Status SuspendProcessToSd(GbxProcessId ownerId,
                                                        const StateSnapshotCallbacks& callbacks,
                                                        std::span<std::uint8_t> scratch) noexcept;

    [[nodiscard]] foundation::Expected<AppPsramArena*>
    ResumeProcessFromSd(GbxProcessId ownerId, std::uint64_t nowTick,
                        const StateSnapshotCallbacks& callbacks,
                        std::span<std::uint8_t> scratch) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    ReclaimLruForBytes(std::size_t requiredBytes, GbxProcessId protectedOwnerId,
                       const StateSnapshotCallbacks& callbacks,
                       std::span<std::uint8_t> scratch) noexcept;

    [[nodiscard]] static foundation::Status FormatStatePath(GbxProcessId ownerId,
                                                            std::span<char> outPath) noexcept;

    [[nodiscard]] const PsramAllocationLease* FindLease(GbxProcessId ownerId) const noexcept;
    [[nodiscard]] PsramPoolStats Stats() const noexcept;

private:
    [[nodiscard]] std::size_t PagesForBytes(std::size_t bytes) const noexcept;
    [[nodiscard]] std::uint16_t FindContiguousRun(std::size_t pageCount) const noexcept;
    void SetPageRun(std::uint16_t firstPage, std::uint16_t pageCount, bool used) noexcept;
    [[nodiscard]] std::size_t FindLeaseIndex(GbxProcessId ownerId) const noexcept;
    [[nodiscard]] std::size_t FindLruVictim(GbxProcessId protectedOwnerId) const noexcept;
    [[nodiscard]] std::size_t LargestFreeRunPages() const noexcept;

    ArenaManager& m_arenaManager;
    std::uint8_t* m_backingBase{nullptr};
    std::size_t m_totalPages{0U};
    std::array<bool, kMaxPages> m_pageUsed{};
    std::array<PsramAllocationLease, kMaxLeases> m_leases{};
    std::uint32_t m_suspendCount{0U};
    std::uint32_t m_resumeCount{0U};
    bool m_initialized{false};
};

} // namespace gbx::kernel::memory
