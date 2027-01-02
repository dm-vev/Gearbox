/*
 * Gearbox6 OS — Bare-metal ESP32-S3
 * File:   Esp32S3WifiOsiQueue.cpp
 */

#include "gbx/Hardware/Realizations/Esp32S3WifiOsiAdapter.hpp"

#include <cstring>

namespace gbx::hardware::realizations
{
namespace
{
class CriticalGuard
{
public:
    explicit CriticalGuard(Esp32S3WifiOsiAdapter& base) noexcept
        : m_owner(base)
        , m_saved(base.EnterCritical())
    {
    }
    ~CriticalGuard() { m_owner.ExitCritical(m_saved); }

private:
    Esp32S3WifiOsiAdapter& m_owner;
    std::uint32_t m_saved;
};
} // namespace
foundation::Expected<std::uint32_t>
Esp32S3WifiOsiAdapter::CreateQueue(std::size_t itemSizeBytes, std::size_t capacity) noexcept
{
    if (itemSizeBytes == 0U || itemSizeBytes > kQueueItemMaxBytes || capacity == 0U ||
        capacity > kQueueMaxItems)
    {
        return foundation::Status{foundation::StatusCode::InvalidArgument};
    }
    const CriticalGuard guard{*this};
    const auto h = AllocSlot(m_queues);
    if (h.has_value())
    {
        m_queues[h.value()].itemSizeBytes = itemSizeBytes;
        m_queues[h.value()].capacity = capacity;
    }
    return h;
}

foundation::Status Esp32S3WifiOsiAdapter::SendQueue(std::uint32_t handle,
                                                    std::span<const std::uint8_t> itemData,
                                                    bool front) noexcept
{
    const CriticalGuard guard{*this};
    if (handle >= kMaxQueues || !m_queues[handle].active)
    {
        return foundation::StatusCode::InvalidHandle;
    }
    QueueSlot& q = m_queues[handle];
    if (itemData.size() != q.itemSizeBytes)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (q.depth >= q.capacity)
    {
        return foundation::StatusCode::QueueFull;
    }
    if (front)
        q.head = (q.head + q.capacity - 1U) % q.capacity;
    std::memcpy(q.items[front ? q.head : q.tail].data(), itemData.data(), q.itemSizeBytes);
    if (!front)
        q.tail = (q.tail + 1U) % q.capacity;
    ++q.depth;
    return foundation::StatusCode::Ok;
}

foundation::Status Esp32S3WifiOsiAdapter::ReceiveQueue(std::uint32_t handle,
                                                       std::span<std::uint8_t> outItemData) noexcept
{
    const CriticalGuard guard{*this};
    if (handle >= kMaxQueues || !m_queues[handle].active)
    {
        return foundation::StatusCode::InvalidHandle;
    }
    QueueSlot& q = m_queues[handle];
    if (outItemData.size() != q.itemSizeBytes)
    {
        return foundation::StatusCode::InvalidArgument;
    }
    if (q.depth == 0U)
    {
        return foundation::StatusCode::QueueEmpty;
    }
    std::memcpy(outItemData.data(), q.items[q.head].data(), q.itemSizeBytes);
    q.head = (q.head + 1U) % q.capacity;
    --q.depth;
    return foundation::StatusCode::Ok;
}

} // namespace gbx::hardware::realizations
