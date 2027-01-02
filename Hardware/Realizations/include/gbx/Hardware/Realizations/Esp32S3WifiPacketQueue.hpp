// Gearbox6 OS - bounded ESP32-S3 packet worker mailbox.
#pragma once

#include <array>
#include <cstdint>
#include <cstring>

#include "gbx/Hardware/Realizations/Esp32S3WifiOsiAdapter.hpp"

namespace gbx::hardware::realizations
{
// libpp@bae8036 pp_create_task requests 200 x 8 bytes and loads the queue
// handle from the first word of the returned wrapper. Both live in PSRAM.
class Esp32S3WifiPacketQueue
{
public:
    void* Create(int length, int size) noexcept
    {
        if (m_handle || length != 200 || size != 8)
        {
            return nullptr;
        }
        m_head = m_count = 0U;
        m_handle = this;
        return &m_handle;
    }
    bool Owns(void* handle) const noexcept { return m_handle && handle == m_handle; }
    void Reset() noexcept { m_handle = nullptr; }
    std::uint32_t Depth(Esp32S3WifiOsiAdapter& osi) const noexcept
    {
        const auto state = osi.EnterCritical();
        const auto size = m_count;
        osi.ExitCritical(state);
        return size;
    }
    bool Transfer(Esp32S3WifiOsiAdapter& osi, void* item, bool send, bool front) noexcept
    {
        const auto state = osi.EnterCritical();
        const bool ready = send ? m_count < m_items.size() : m_count != 0U;
        if (ready && send)
        {
            if (front)
                m_head = (m_head + m_items.size() - 1U) % m_items.size();
            auto& next = m_items[front ? m_head : (m_head + m_count) % m_items.size()];
            std::memcpy(next.data(), item, next.size());
            ++m_count;
        }
        else if (ready)
        {
            const auto& first = m_items[m_head];
            std::memcpy(item, first.data(), first.size());
            m_head = (m_head + 1U) % m_items.size();
            --m_count;
        }
        osi.ExitCritical(state);
        return ready;
    }

private:
    void* m_handle{};
    std::uint32_t m_head{};
    std::uint32_t m_count{};
    std::array<std::array<std::uint8_t, 8>, 200> m_items{};
};
} // namespace gbx::hardware::realizations
