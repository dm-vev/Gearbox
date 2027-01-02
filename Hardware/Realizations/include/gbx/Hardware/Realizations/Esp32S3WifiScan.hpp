// Gearbox6 OS - ESP32-S3 nonblocking station scan (World0).
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::hardware::realizations
{
// libnet80211@bae8036 wifi_copy_ap_record writes 92 bytes. Keep one record on the
// caller's stack. The final 40 bytes contain cipher, PHY and regulatory details.
struct WifiApRecord
{
    std::array<std::uint8_t, 6> bssid{};
    std::array<char, 33> ssid{};
    std::uint8_t channel{};
    std::uint32_t secondary{};
    std::int8_t rssi{};
    std::array<std::uint8_t, 3> padding{};
    std::uint32_t authMode{};
    std::array<std::uint8_t, 40> details{};
};
static_assert(sizeof(WifiApRecord) == 92U && offsetof(WifiApRecord, channel) == 39U &&
              offsetof(WifiApRecord, rssi) == 44U && offsetof(WifiApRecord, authMode) == 48U);

class Esp32S3WifiScan
{
public:
    [[nodiscard]] foundation::Status Start(bool associated) noexcept;
    [[nodiscard]] foundation::Expected<std::uint16_t> Count() const noexcept;
    [[nodiscard]] foundation::Status Read(WifiApRecord& record) const noexcept;
    void Finish() noexcept;
    [[nodiscard]] bool Active() const noexcept { return m_state.load() != State::Idle; }
    void Complete(bool success) noexcept
    {
        auto expected = State::Pending;
        m_state.compare_exchange_strong(expected, success ? State::Ready : State::Failed);
    }

private:
    enum class State : std::uint32_t
    {
        Idle,
        Pending,
        Ready,
        Failed
    };
    std::atomic<State> m_state{State::Idle};
    bool m_startedRadio{};
};
} // namespace gbx::hardware::realizations
