/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (ProcessManagement)
 * Module: GbxKernelProcess
 * File:   RunQueue.hpp
 *
 * Declares RunQueue, an O(1) priority bitmap run queue backed by fixed-size
 * intrusive index FIFO lists for a single core affinity domain. Zero heap.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/BitSet.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Kernel/Abi/ProcessManagement/ProcessTypes.h"

namespace gbx::kernel::process
{

/// O(1) priority bitmap run queue backed by fixed-size intrusive index FIFO lists.
/// Each instance serves one core affinity domain (Core 0 realtime or Core 1 general/apps).
class RunQueue
{
public:
    static constexpr std::size_t kPriorityLevels = GBX_PRIORITY_MAX + 1U;
    static constexpr std::size_t kMaxQueueNodes = 64U;
    static constexpr std::uint16_t kInvalidNode = 0xFFFFU;

    explicit RunQueue(GbxCoreAffinity coreDomain = GBX_CORE_1_GENERAL) noexcept;

    [[nodiscard]] bool AcceptsAffinity(GbxCoreAffinity affinity) const noexcept;
    [[nodiscard]] foundation::Status Enqueue(std::uint16_t taskId, std::uint8_t priority,
                                             GbxCoreAffinity affinity) noexcept;
    [[nodiscard]] foundation::Status EnqueueFront(std::uint16_t taskId, std::uint8_t priority,
                                                  GbxCoreAffinity affinity) noexcept;
    [[nodiscard]] foundation::Status Remove(std::uint16_t taskId) noexcept;
    [[nodiscard]] foundation::Expected<std::uint16_t> DequeueHighest() noexcept;
    [[nodiscard]] foundation::Expected<std::uint16_t> PeekHighest() const noexcept;
    [[nodiscard]] foundation::Status Reprioritize(std::uint16_t taskId,
                                                  std::uint8_t newPriority) noexcept;

    [[nodiscard]] bool Contains(std::uint16_t taskId) const noexcept;
    [[nodiscard]] bool IsEmpty() const noexcept;
    [[nodiscard]] std::size_t Size() const noexcept;
    [[nodiscard]] std::uint8_t HighestPriority() const noexcept;
    [[nodiscard]] GbxCoreAffinity CoreDomain() const noexcept;

    void Clear() noexcept;

private:
    struct QueueNode
    {
        std::uint16_t prev{kInvalidNode};
        std::uint16_t next{kInvalidNode};
        std::uint8_t priority{0U};
        GbxCoreAffinity affinity{GBX_CORE_ANY};
        bool queued{false};
    };

    struct PriorityBucket
    {
        std::uint16_t head{kInvalidNode};
        std::uint16_t tail{kInvalidNode};
    };

    void LinkHead(std::uint16_t taskId, std::uint8_t priority) noexcept;
    void LinkTail(std::uint16_t taskId, std::uint8_t priority) noexcept;
    void UnlinkNode(std::uint16_t taskId) noexcept;

    GbxCoreAffinity m_coreDomain{GBX_CORE_1_GENERAL};
    foundation::BitSet<kPriorityLevels> m_readyBitmap{};
    std::array<PriorityBucket, kPriorityLevels> m_buckets{};
    std::array<QueueNode, kMaxQueueNodes> m_nodes{};
    std::size_t m_count{0U};
};

} // namespace gbx::kernel::process
