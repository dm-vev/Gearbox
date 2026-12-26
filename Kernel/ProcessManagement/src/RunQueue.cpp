/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (ProcessManagement)
 * Module: GbxKernelProcess
 * File:   RunQueue.cpp
 *
 * Implements O(1) priority-bitmap RunQueue enqueue/dequeue/unlink operations
 * over fixed-size intrusive doubly-linked index buckets. Zero heap allocation.
 */

#include "gbx/Kernel/ProcessManagement/RunQueue.hpp"

namespace gbx::kernel::process
{

RunQueue::RunQueue(GbxCoreAffinity coreDomain) noexcept
    : m_coreDomain(coreDomain)
{
}

bool RunQueue::AcceptsAffinity(GbxCoreAffinity affinity) const noexcept
{
    if (affinity == GBX_CORE_ANY)
    {
        return true;
    }
    return affinity == m_coreDomain;
}

foundation::Status RunQueue::Enqueue(std::uint16_t taskId, std::uint8_t priority,
                                     GbxCoreAffinity affinity) noexcept
{
    if (taskId >= kMaxQueueNodes || priority > GBX_PRIORITY_MAX)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (!AcceptsAffinity(affinity))
    {
        return foundation::StatusCode::AccessDenied;
    }
    QueueNode& node = m_nodes[taskId];
    if (node.queued)
    {
        return foundation::StatusCode::AlreadyExists;
    }
    node.affinity = affinity;
    LinkTail(taskId, priority);
    return foundation::Status::ok();
}

foundation::Status RunQueue::EnqueueFront(std::uint16_t taskId, std::uint8_t priority,
                                          GbxCoreAffinity affinity) noexcept
{
    if (taskId >= kMaxQueueNodes || priority > GBX_PRIORITY_MAX)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (!AcceptsAffinity(affinity))
    {
        return foundation::StatusCode::AccessDenied;
    }
    QueueNode& node = m_nodes[taskId];
    if (node.queued)
    {
        return foundation::StatusCode::AlreadyExists;
    }
    node.affinity = affinity;
    LinkHead(taskId, priority);
    return foundation::Status::ok();
}

foundation::Status RunQueue::Remove(std::uint16_t taskId) noexcept
{
    if (taskId >= kMaxQueueNodes)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (!m_nodes[taskId].queued)
    {
        return foundation::StatusCode::NotFound;
    }
    UnlinkNode(taskId);
    return foundation::Status::ok();
}

foundation::Expected<std::uint16_t> RunQueue::DequeueHighest() noexcept
{
    const std::size_t highest = m_readyBitmap.find_highest_set();
    if (highest == foundation::BitSet<kPriorityLevels>::kInvalidIndex)
    {
        return foundation::Status{foundation::StatusCode::QueueEmpty};
    }
    const std::uint16_t taskId = m_buckets[highest].head;
    UnlinkNode(taskId);
    return taskId;
}

foundation::Expected<std::uint16_t> RunQueue::PeekHighest() const noexcept
{
    const std::size_t highest = m_readyBitmap.find_highest_set();
    if (highest == foundation::BitSet<kPriorityLevels>::kInvalidIndex)
    {
        return foundation::Status{foundation::StatusCode::QueueEmpty};
    }
    return m_buckets[highest].head;
}

foundation::Status RunQueue::Reprioritize(std::uint16_t taskId, std::uint8_t newPriority) noexcept
{
    if (taskId >= kMaxQueueNodes || newPriority > GBX_PRIORITY_MAX)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    QueueNode& node = m_nodes[taskId];
    if (!node.queued)
    {
        return foundation::StatusCode::NotFound;
    }
    if (node.priority == newPriority)
    {
        return foundation::Status::ok();
    }
    UnlinkNode(taskId);
    LinkTail(taskId, newPriority);
    return foundation::Status::ok();
}

bool RunQueue::Contains(std::uint16_t taskId) const noexcept
{
    return taskId < kMaxQueueNodes && m_nodes[taskId].queued;
}

bool RunQueue::IsEmpty() const noexcept
{
    return m_count == 0U;
}

std::size_t RunQueue::Size() const noexcept
{
    return m_count;
}

std::uint8_t RunQueue::HighestPriority() const noexcept
{
    const std::size_t highest = m_readyBitmap.find_highest_set();
    if (highest == foundation::BitSet<kPriorityLevels>::kInvalidIndex)
    {
        return 0U;
    }
    return static_cast<std::uint8_t>(highest);
}

GbxCoreAffinity RunQueue::CoreDomain() const noexcept
{
    return m_coreDomain;
}

void RunQueue::Clear() noexcept
{
    m_readyBitmap.reset_all();
    m_buckets.fill(PriorityBucket{});
    m_nodes.fill(QueueNode{});
    m_count = 0U;
}

void RunQueue::LinkHead(std::uint16_t taskId, std::uint8_t priority) noexcept
{
    QueueNode& node = m_nodes[taskId];
    PriorityBucket& bucket = m_buckets[priority];
    node.prev = kInvalidNode;
    node.next = bucket.head;
    node.priority = priority;
    node.queued = true;

    if (bucket.head != kInvalidNode)
    {
        m_nodes[bucket.head].prev = taskId;
    }
    else
    {
        bucket.tail = taskId;
        m_readyBitmap.set(priority);
    }
    bucket.head = taskId;
    ++m_count;
}

void RunQueue::LinkTail(std::uint16_t taskId, std::uint8_t priority) noexcept
{
    QueueNode& node = m_nodes[taskId];
    PriorityBucket& bucket = m_buckets[priority];
    node.prev = bucket.tail;
    node.next = kInvalidNode;
    node.priority = priority;
    node.queued = true;

    if (bucket.tail != kInvalidNode)
    {
        m_nodes[bucket.tail].next = taskId;
    }
    else
    {
        bucket.head = taskId;
        m_readyBitmap.set(priority);
    }
    bucket.tail = taskId;
    ++m_count;
}

void RunQueue::UnlinkNode(std::uint16_t taskId) noexcept
{
    QueueNode& node = m_nodes[taskId];
    PriorityBucket& bucket = m_buckets[node.priority];

    if (node.prev != kInvalidNode)
    {
        m_nodes[node.prev].next = node.next;
    }
    else
    {
        bucket.head = node.next;
    }

    if (node.next != kInvalidNode)
    {
        m_nodes[node.next].prev = node.prev;
    }
    else
    {
        bucket.tail = node.prev;
    }

    if (bucket.head == kInvalidNode)
    {
        m_readyBitmap.clear(node.priority);
    }

    node.prev = kInvalidNode;
    node.next = kInvalidNode;
    node.queued = false;
    --m_count;
}

} // namespace gbx::kernel::process
