/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3WifiOsiPool.hpp
 *
 * Two-tier DRAM DMA and PSRAM control memory allocator for the Wi-Fi radio OSI shim.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::hardware::realizations
{

enum class WifiOsiPoolRegion : std::uint8_t
{
    DramDma = 0U,
    PsramControl = 1U,
};

struct WifiOsiPoolStats
{
    std::size_t dramSlotsTotal{0U};
    std::size_t dramSlotsUsed{0U};
    std::size_t psramBlocksTotal{0U};
    std::size_t psramBlocksUsed{0U};
    std::size_t activeBytes{0U};
    std::uint32_t allocFailures{0U};
};

// Two-tier zero-heap Wi-Fi OSI allocator backing 32 KiB internal DRAM DMA frames
// (up to 1600 B per Wi-Fi MAC frame) and 128 KiB PSRAM control allocations via
// caller-supplied backing spans (zero static DRAM footprint unless instantiated).
class Esp32S3WifiOsiPool
{
public:
    static constexpr std::size_t kDramTargetBytes = 32U * 1024U;
    static constexpr std::size_t kDramDmaSlotBytes = 1600U;
    static constexpr std::size_t kDramBlockBytes = 64U;
    static constexpr std::size_t kMaxDramBlocks = kDramTargetBytes / kDramBlockBytes;
    static constexpr std::size_t kMaxDramSlots = kMaxDramBlocks;
    static constexpr std::size_t kPsramTargetBytes = 128U * 1024U;
    static constexpr std::size_t kPsramBlockBytes = 256U;
    static constexpr std::size_t kMaxPsramBlocks = 512U;

    Esp32S3WifiOsiPool() noexcept = default;

    [[nodiscard]] foundation::Status
    AttachBacking(std::span<std::uint8_t> dramDmaSpan,
                  std::span<std::uint8_t> psramControlSpan) noexcept;

    [[nodiscard]] foundation::Expected<void*> Allocate(std::size_t sizeBytes,
                                                       WifiOsiPoolRegion preferred) noexcept;
    [[nodiscard]] foundation::Expected<void*> Reallocate(void* pointer,
                                                         std::size_t newSizeBytes) noexcept;
    [[nodiscard]] foundation::Status Free(void* pointer) noexcept;
    [[nodiscard]] bool OwnsPointer(const void* pointer) const noexcept;
    [[nodiscard]] WifiOsiPoolStats Stats() const noexcept;

private:
    struct BlockMeta
    {
        std::uint16_t runBlocks{0U};
        std::uint16_t requestedBytes{0U};
        bool occupied{false};
    };

    [[nodiscard]] static void* AllocBlockRun(std::span<std::uint8_t> baseSpan,
                                             std::span<BlockMeta> meta, std::size_t blockBytes,
                                             std::size_t sizeBytes, std::size_t& usedBlocks,
                                             std::size_t& activeBytes) noexcept;
    [[nodiscard]] static std::size_t FindBlockRun(std::span<std::uint8_t> baseSpan,
                                                  std::span<const BlockMeta> meta,
                                                  std::size_t blockBytes,
                                                  const void* pointer) noexcept;

    std::span<std::uint8_t> m_dramSpan{};
    std::span<std::uint8_t> m_psramSpan{};
    std::size_t m_dramBlockCount{0U};
    std::size_t m_psramBlockCount{0U};
    std::array<BlockMeta, kMaxDramBlocks> m_dramMeta{};
    std::array<BlockMeta, kMaxPsramBlocks> m_psramMeta{};
    std::size_t m_dramUsedBlocks{0U};
    std::size_t m_dramUsedAllocs{0U};
    std::size_t m_psramUsedBlocks{0U};
    std::size_t m_activeBytes{0U};
    std::uint32_t m_allocFailures{0U};
};

} // namespace gbx::hardware::realizations
