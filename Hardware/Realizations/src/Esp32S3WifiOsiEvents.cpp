/*
 * Gearbox6 OS — Bare-metal ESP32-S3
 * File:   Esp32S3WifiOsiEvents.cpp
 */

#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiOsiExtended.hpp"
#include <cstring>
namespace gbx::hardware::realizations
{
void DrainWifiEvents(Esp32S3WifiBlobBridge& bridge) noexcept
{
    auto* osi = GetBoundWifiBlobOsi();
    Esp32S3WifiOsiExtended::DriverEvent event;
    for (unsigned i = 0; osi && i < 4U && osi->Pop(event); ++i)
    {
        if (std::strcmp(event.base.data(), "WIFI_EVENT") != 0)
            continue;
        // Complete scans on Core 0 without re-entering the driver from its callback.
        if (event.id == 1)
        {
            std::uint32_t status{1U};
            if (event.size >= sizeof(status))
                std::memcpy(&status, event.payload.data(), sizeof(status));
            Esp32S3WifiBlobBridge::ReportScanDone(status == 0U);
        }
        // STA_STOP, STA_CONNECTED, STA_DISCONNECTED in the blob event ABI.
        if (event.id == 3 || event.id == 5)
            bridge.MarkStaConnected(false, 0);
        if (event.id == 4)
            bridge.MarkStaConnected(true, bridge.RssiDbm());
    }
}

bool Esp32S3WifiOsiExtended::Post(const char* base, std::int32_t id, const void* data,
                                  std::size_t size, std::uint32_t ticks) noexcept
{
    if (!base || std::strlen(base) >= m_events[0].base.size() || (size && !data) ||
        size > m_events[0].payload.size())
        return false;
    const auto start = m_base.MonotonicTimeUs();
    for (;;)
    {
        auto saved = m_base.EnterCritical();
        if (m_eventCount < m_events.size())
        {
            auto& event = m_events[(m_eventHead + m_eventCount) % m_events.size()];
            event = {};
            event.id = id;
            event.size = size;
            std::memcpy(event.base.data(), base, std::strlen(base));
            if (size)
                std::memcpy(event.payload.data(), data, size);
            ++m_eventCount;
            m_base.ExitCritical(saved);
            return true;
        }
        const auto elapsed = (m_base.MonotonicTimeUs() - start) / 1000U;
        const auto left = ticks == UINT32_MAX ? ticks
                          : elapsed >= ticks  ? 0U
                                              : ticks - static_cast<std::uint32_t>(elapsed);
        const bool parked = Wait(0x600U, left);
        m_base.ExitCritical(saved);
        if (!parked)
            return false;
    }
}

bool Esp32S3WifiOsiExtended::Pop(DriverEvent& event) noexcept
{
    auto saved = m_base.EnterCritical();
    if (!m_eventCount)
    {
        m_base.ExitCritical(saved);
        return false;
    }
    event = m_events[m_eventHead];
    m_eventHead = (m_eventHead + 1U) % m_events.size();
    --m_eventCount;
    m_base.ExitCritical(saved);
    Signal(0x600U);
    return true;
}

foundation::Expected<std::uint32_t>
Esp32S3WifiOsiExtended::CreateCore0Task(WifiOsiTaskEntry entry, void* arg, std::uint32_t coreId,
                                        std::uint32_t stack, std::uint32_t priority) noexcept
{
    if (!m_schedHooks.start || !m_schedHooks.stop)
        return foundation::Status{foundation::StatusCode::NotSupported};
    if (entry == nullptr)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InvalidArgument});
    }
    if (coreId != 0U)
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::AccessDenied});
    }
    const std::uint32_t saved = m_base.EnterCritical();
    for (std::uint32_t i = 0U; i < static_cast<std::uint32_t>(kMaxRadioTasks); ++i)
    {
        if (!m_tasks[i].active)
        {
            if (!m_schedHooks.start(m_schedHooks.context, i, entry, arg, stack, priority))
            {
                m_base.ExitCritical(saved);
                return foundation::Status{foundation::StatusCode::OutOfMemory};
            }
            m_tasks[i] = RadioTaskSlot{entry, arg, true};
            ++m_activeTasks;
            m_base.ExitCritical(saved);
            return i;
        }
    }
    m_base.ExitCritical(saved);
    return foundation::unexpected(foundation::Status{foundation::StatusCode::OutOfMemory});
}

foundation::Status Esp32S3WifiOsiExtended::DeleteCore0Task(std::uint32_t handle) noexcept
{
    const std::uint32_t saved = m_base.EnterCritical();
    if (handle >= kMaxRadioTasks || !m_tasks[handle].active)
    {
        m_base.ExitCritical(saved);
        return foundation::StatusCode::InvalidHandle;
    }
    if (!m_schedHooks.stop(m_schedHooks.context, handle))
    {
        m_base.ExitCritical(saved);
        return foundation::StatusCode::InvalidState;
    }
    m_tasks[handle] = RadioTaskSlot{};
    --m_activeTasks;
    m_base.ExitCritical(saved);
    return foundation::StatusCode::Ok;
}

foundation::Expected<std::uint32_t> Esp32S3WifiOsiExtended::WaitEventBits(std::uint32_t handle,
                                                                          std::uint32_t waitMask,
                                                                          bool clearOnExit,
                                                                          bool waitAll) noexcept
{
    auto cur = m_base.ReadEventBits(handle);
    if (!cur.has_value())
    {
        return cur;
    }
    const std::uint32_t matched = (*cur) & waitMask;
    if (waitAll ? (matched != waitMask) : (matched == 0U))
    {
        return foundation::unexpected(foundation::Status{foundation::StatusCode::WouldBlock});
    }
    if (clearOnExit)
    {
        static_cast<void>(m_base.ClearEventBits(handle, matched));
    }
    return *cur;
}

} // namespace gbx::hardware::realizations
