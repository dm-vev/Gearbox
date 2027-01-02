/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3WifiPhyInit.cpp
 *
 * ESP32-S3 default `esp_phy_init_data_t` (128 B in `.rodata`), PHY critical
 * sections, silent gated radio printf hooks, and minimal zero-heap libc shims
 * required by Espressif's Apache-2.0 radio archives.
 */

#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "Esp32S3WifiBlobOsiV9Internal.hpp"
#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
extern "C" __attribute__((weak)) void GbxWifiDiagLog(const char* /*msg*/) noexcept {}
extern "C" __attribute__((weak)) void GbxWifiDiagLogRc(const char* /*tag*/, int /*rc*/) noexcept {}
#endif

namespace gbx::hardware::realizations
{
namespace
{

// Verified default ESP32-S3 PHY init parameters (Espressif esp-idf Apache-2.0
// `components/esp_phy/esp32s3/phy_init_data.c`, 20 dBm max TX cap = 0x50).
alignas(4) constexpr std::array<std::uint8_t, 128> kDefaultEsp32S3PhyInitData{{
    0x00, 0x00, 0x50, 0x50, 0x50, 0x4C, 0x4C, 0x48, 0x4C, 0x48, 0x48, 0x44, 0x4A, 0x46, 0x46, 0x42,
    0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x74,
}};

#if defined(GEARBOX_TARGET_ESP32S3)
extern "C"
{
    void phy_init_param_set(int combo);
    void phy_bbpll_en_usb(bool en);
    void phy_wifi_enable_set(int enable);
    void phy_wakeup_init();
    void phy_close_rf();
    int register_chipv7_phy(const void* initData, void* calData, int calMode);
    int esp_wifi_set_mode(int mode);
    int esp_wifi_start();
    int esp_wifi_scan_start(const void* config, bool block);
    int esp_wifi_scan_stop();
    int esp_wifi_scan_get_ap_num(std::uint16_t* number);
    int esp_wifi_scan_get_ap_record(void* apRecord);
}
#endif

} // namespace

namespace blob_osi_detail
{
namespace
{
bool g_phyCalibrated = false;
bool g_phyEnabled = false;
} // namespace

bool IsRadioPhyCalibrated() noexcept
{
    return g_phyCalibrated;
}
void SetRadioPhyCalibrated(bool calibrated) noexcept
{
    g_phyCalibrated = calibrated;
}
bool IsRadioPhyEnabled() noexcept
{
    return g_phyEnabled;
}
void SetRadioPhyEnabled(bool enabled) noexcept
{
    g_phyEnabled = enabled;
}
} // namespace blob_osi_detail

#if defined(GEARBOX_TARGET_ESP32S3)
namespace
{

std::uint32_t g_phySavedIrq = 0U;
std::uint32_t g_phyCritDepth = 0U;
alignas(4) std::array<std::uint8_t, 2048> g_phyCalData{};

} // namespace

extern "C"
{

    void phy_enter_critical()
    {
        if (g_phyCritDepth == 0U)
        {
            auto* osi = GetBoundWifiBlobOsi();
            g_phySavedIrq = (osi != nullptr) ? osi->Base().EnterCritical() : 0U;
        }
        ++g_phyCritDepth;
    }

    void phy_exit_critical()
    {
        if (g_phyCritDepth == 0U)
        {
            return;
        }
        --g_phyCritDepth;
        if (g_phyCritDepth == 0U)
        {
            auto* osi = GetBoundWifiBlobOsi();
            if (osi != nullptr)
            {
                osi->Base().ExitCritical(g_phySavedIrq);
            }
        }
    }

    void free(void* ptr)
    {
        auto* osi = GetBoundWifiBlobOsi();
        if (osi != nullptr && ptr != nullptr)
        {
            static_cast<void>(osi->FreeTiered(ptr));
        }
    }

    int snprintf(char* buf, std::size_t size, const char* fmt, ...)
    {
        if (buf == nullptr || size == 0U || fmt == nullptr)
        {
            return 0;
        }
        std::size_t i = 0U;
        while ((i + 1U) < size && fmt[i] != '\0')
        {
            buf[i] = fmt[i];
            ++i;
        }
        buf[i] = '\0';
        return static_cast<int>(i);
    }

    int sprintf(char* buf, const char* fmt, ...)
    {
        if (buf == nullptr || fmt == nullptr)
        {
            return 0;
        }
        std::size_t i = 0U;
        while (i < 63U && fmt[i] != '\0')
        {
            buf[i] = fmt[i];
            ++i;
        }
        buf[i] = '\0';
        return static_cast<int>(i);
    }

} // extern "C"
#endif

foundation::Status InitEsp32S3RadioPhy() noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    if (blob_osi_detail::IsRadioPhyCalibrated())
    {
        blob_osi_detail::BlobPhyEnable();
        return foundation::Status::ok();
    }
    GbxWifiDiagLog("[WiFi] phy_pwr");
    blob_osi_detail::BlobWifiPowerDomainOn();
    phy_init_param_set(1);
    phy_bbpll_en_usb(true);
    GbxWifiDiagLog("[WiFi] phy_reg");
    const int rc = register_chipv7_phy(kDefaultEsp32S3PhyInitData.data(), g_phyCalData.data(), 2);
    if (rc < 0)
    {
        GbxWifiDiagLog("[WiFi] phy_reg FAIL");
        return foundation::StatusCode::HardwareFault;
    }
    blob_osi_detail::SetRadioPhyCalibrated(true);
    blob_osi_detail::SetRadioPhyEnabled(true);
    GbxWifiDiagLog("[WiFi] phy_en");
    phy_wifi_enable_set(1);
    return foundation::Status::ok();
#else
    return (kDefaultEsp32S3PhyInitData[111] == 0x74U) ? foundation::Status::ok()
                                                      : foundation::StatusCode::HardwareFault;
#endif
}

#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
namespace
{

void UpsertWifiScanApRecord(const std::array<std::uint8_t, 256U>& rawRec,
                            std::span<WifiScanApRecord> out, std::size_t& outCount) noexcept
{
    std::size_t ssidLen = 0U;
    while (ssidLen < 32U && rawRec[6U + ssidLen] != 0U)
    {
        ++ssidLen;
    }
    if (ssidLen == 0U)
    {
        return;
    }
    const std::string_view ssidView{reinterpret_cast<const char*>(rawRec.data() + 6U), ssidLen};
    const auto rssi = static_cast<std::int8_t>(rawRec[44U]);
    for (std::size_t j = 0U; j < outCount; ++j)
    {
        if (std::string_view{out[j].ssid.data(), out[j].ssidLength} == ssidView)
        {
            if (rssi > out[j].rssiDbm)
            {
                out[j].rssiDbm = rssi;
                out[j].channel = rawRec[39U];
                out[j].authMode = rawRec[48U];
            }
            return;
        }
    }
    if (outCount < out.size())
    {
        WifiScanApRecord& dst = out[outCount++];
        dst.ssid.fill('\0');
        std::memcpy(dst.ssid.data(), rawRec.data() + 6U, ssidLen);
        dst.ssidLength = static_cast<std::uint8_t>(ssidLen);
        dst.channel = rawRec[39U];
        dst.rssiDbm = rssi;
        dst.authMode = rawRec[48U];
    }
}

} // namespace
#endif

foundation::Status Esp32S3WifiBlobBridge::ScanNearbyNetworks(std::span<WifiScanApRecord> out,
                                                             std::size_t& outCount) noexcept
{
    outCount = 0U;
    if (out.empty())
    {
        return foundation::Status::ok();
    }
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
    if (!m_initialized)
    {
        GbxWifiDiagLog("[WiFi] init...");
        const auto initSt = Initialize(BuildDefaultWifiInitConfig());
        if (!initSt.is_ok())
        {
            GbxWifiDiagLog("[WiFi] init FAIL");
            return initSt;
        }
    }
    if (m_staState == WifiStaState::Idle || m_staState == WifiStaState::Disconnected)
    {
        GbxWifiDiagLog("[WiFi] start...");
        if (esp_wifi_set_mode(1) != 0 || esp_wifi_start() != 0)
        {
            GbxWifiDiagLog("[WiFi] start FAIL");
            return foundation::StatusCode::HardwareFault;
        }
    }
    GbxWifiDiagLog("[WiFi] scan_start...");
    if (esp_wifi_scan_start(nullptr, true) != 0)
    {
        GbxWifiDiagLog("[WiFi] scan_start FAIL");
        static_cast<void>(esp_wifi_scan_stop());
        return foundation::StatusCode::HardwareFault;
    }
    GbxWifiDiagLog("[WiFi] scan_done");
    std::uint16_t rawCount = 0U;
    static_cast<void>(esp_wifi_scan_get_ap_num(&rawCount));
    const std::uint16_t limit = (rawCount < 32U) ? rawCount : 32U;
    alignas(4) std::array<std::uint8_t, 256U> rawRec{};
    for (std::uint16_t i = 0U; i < limit; ++i)
    {
        rawRec.fill(0U);
        if (esp_wifi_scan_get_ap_record(rawRec.data()) != 0)
        {
            break;
        }
        UpsertWifiScanApRecord(rawRec, out, outCount);
    }
    return foundation::Status::ok();
#else
    return foundation::Status::ok();
#endif
}

} // namespace gbx::hardware::realizations

#if defined(GEARBOX_TARGET_ESP32S3)
// Minimal non-ROM symbols referenced by Espressif radio archives when Mesh/FTM are disabled.
// clang-format off
extern "C"
{
    const char* WIFI_EVENT = "WIFI_EVENT";
    extern const std::uint8_t g_espnow_user_oui[3] = {0x18U, 0xFEU, 0x34U};
    std::uint8_t g_mt[16]{};
    extern const std::uint8_t regdomain_table[16]{};
    extern const std::uint8_t regulatory_data[16]{};
    int mt_get_peer_info(void*, void*) { return -1; }
    int mesh_get_rssi_threshold() { return -127; }
    void mesh_clear_parent_candidate() {}
    void* mesh_get_parent_candidate() { return nullptr; }
    void* mesh_get_parent_monitor_config() { return nullptr; }
    int ieee80211_init_mesh_assoc_ie(void*, void*) { return 0; }
    int ieee80211_vnd_mesh_quick_get(void*, void*) { return 0; } int ieee80211_vnd_mesh_quick_set(void*, void*) { return 0; }
    int ieee80211_vnd_mesh_roots_get(void*, void*) { return 0; } int ieee80211_vnd_mesh_roots_set(void*, void*) { return 0; }
    int mesh_set_ie_crypto_config(void*) { return 0; } int mesh_set_parent_candidate(void*) { return 0; } int mesh_set_parent_monitor_config(void*) { return 0; } int mesh_set_rssi_threshold(int) { return 0; }
#define GBX_FTM(s) std::int32_t est_PHY_INIT_FTM_COMP_##s=0, est_PHY_INIT_FTM_COMP_##s##_DIS=0, est_PHY_RESP_FTM_COMP_##s=0, est_PHY_RESP_FTM_COMP_##s##_DIS=0
    GBX_FTM(20_20D_MHZ); GBX_FTM(20_20U_MHZ); GBX_FTM(20_40D_MHZ); GBX_FTM(20_40U_MHZ); GBX_FTM(40_40D_MHZ); GBX_FTM(40_40U_MHZ);
#undef GBX_FTM
}
// clang-format on
#endif
