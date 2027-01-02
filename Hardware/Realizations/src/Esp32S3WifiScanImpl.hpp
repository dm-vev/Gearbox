// Gearbox6 OS - radio operations private to Esp32S3WifiBlobGlue.cpp.
#pragma once

namespace gbx::hardware::realizations
{
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
extern "C"
{
    int esp_wifi_sta_get_rssi(int* dbm);
    int esp_wifi_scan_start(const void* config, bool block);
    int esp_wifi_scan_get_ap_num(std::uint16_t* count);
    int esp_wifi_scan_get_ap_record(WifiApRecord* record);
    int esp_wifi_scan_stop();
    int esp_wifi_clear_ap_list();
}
#endif

void Esp32S3WifiBlobBridge::RefreshRssi() noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
    int sample{};
    m_rssiDbm =
        IsStaConnected() && esp_wifi_sta_get_rssi(&sample) == 0 && sample >= -127 && sample < 0
            ? static_cast<std::int8_t>(sample)
            : 0;
#endif
}

foundation::Status Esp32S3WifiScan::Start(bool associated) noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
    if (Active())
    {
        return foundation::StatusCode::Busy;
    }
    if (!associated && (esp_wifi_set_mode(kEspWifiModeSta) != 0 || esp_wifi_start() != 0))
    {
        return foundation::StatusCode::HardwareFault;
    }
    m_startedRadio = !associated;
    m_state.store(State::Pending);
    // Null config selects the driver's default active, all-channel scan.
    if (esp_wifi_scan_start(nullptr, false) != 0)
    {
        m_state.store(State::Failed);
        Finish();
        return foundation::StatusCode::HardwareFault;
    }
    return foundation::Status::ok();
#else
    (void)associated;
    return foundation::StatusCode::NotSupported;
#endif
}

foundation::Expected<std::uint16_t> Esp32S3WifiScan::Count() const noexcept
{
    const auto state = m_state.load();
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
    std::uint16_t count{};
    if (state == State::Ready && esp_wifi_scan_get_ap_num(&count) == 0)
    {
        return count;
    }
#endif
    return foundation::unexpected(foundation::Status{state == State::Pending
                                                         ? foundation::StatusCode::WouldBlock
                                                         : foundation::StatusCode::HardwareFault});
}

foundation::Status Esp32S3WifiScan::Read(WifiApRecord& record) const noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
    if (m_state.load() == State::Ready && esp_wifi_scan_get_ap_record(&record) == 0)
    {
        return foundation::Status::ok();
    }
#else
    (void)record;
#endif
    return foundation::StatusCode::HardwareFault;
}

void Esp32S3WifiScan::Finish() noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
    const auto state = m_state.exchange(State::Idle);
    if (state == State::Idle)
    {
        return;
    }
    if (state == State::Pending)
    {
        (void)esp_wifi_scan_stop();
    }
    (void)esp_wifi_clear_ap_list();
    if (m_startedRadio)
    {
        (void)esp_wifi_stop();
    }
    m_startedRadio = false;
#endif
}
} // namespace gbx::hardware::realizations
