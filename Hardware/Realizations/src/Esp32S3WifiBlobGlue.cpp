/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3WifiBlobGlue.cpp
 *
 * Links Gearbox6's SPSC Ethernet II netif bridge to Espressif's Apache-2.0
 * `esp_wifi_init_internal`, `esp_wifi_internal_reg_rxcb`, and
 * `esp_wifi_internal_tx` on ESP32-S3, with deterministic loopback on Host.
 * Zero FreeRTOS headers or runtime dependencies.
 */

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"

namespace gbx::hardware::realizations
{
namespace
{

Esp32S3WifiBlobBridge* g_activeBridge = nullptr;

#if defined(GEARBOX_TARGET_ESP32S3)
extern "C"
{
    using WifiRxCb = int (*)(void* buffer, std::uint16_t len, void* eb);

    int esp_wifi_init_internal(const EspWifiInitConfig* config);
    int esp_wifi_internal_reg_rxcb(int ifx, WifiRxCb fn);
    int esp_wifi_internal_tx(int ifx, void* buffer, std::uint16_t len);
    void esp_wifi_internal_free_rx_buffer(void* buffer);
    int esp_wifi_register_wpa_cb_internal(const void* cb);
    int esp_wifi_set_sta_key_internal(int alg, const std::uint8_t* addr, int keyIdx, int setTx,
                                      const std::uint8_t* seq, std::size_t seqLen,
                                      const std::uint8_t* key, std::size_t keyLen,
                                      std::uint32_t keyFlag);
    int esp_wifi_auth_done_internal();
}
#endif

} // namespace

#if defined(GEARBOX_TARGET_ESP32S3)
// Minimal non-ROM symbols referenced by Espressif's esp32s3 radio archives
// (`libnet80211.a`, `libpp.a`, `libphy.a`) when optional Mesh/FTM/ESP-NOW
// subsystems are not linked.
extern "C"
{
    const char* WIFI_EVENT = "WIFI_EVENT";
    extern const std::uint8_t g_espnow_user_oui[3] = {0x18U, 0xFEU, 0x34U};
    std::uint8_t g_mt[16]{};
    extern const std::uint8_t regdomain_table[16]{};
    extern const std::uint8_t regulatory_data[16]{};

    int mt_get_peer_info(void*, void*)
    {
        return -1;
    }

    int ieee80211_init_mesh_assoc_ie(void*, void*)
    {
        return 0;
    }
    int ieee80211_vnd_mesh_quick_get(void*, void*)
    {
        return 0;
    }
    int ieee80211_vnd_mesh_quick_set(void*, void*)
    {
        return 0;
    }
    int ieee80211_vnd_mesh_roots_get(void*, void*)
    {
        return 0;
    }
    int ieee80211_vnd_mesh_roots_set(void*, void*)
    {
        return 0;
    }
    void mesh_clear_parent_candidate() {}
    void* mesh_get_parent_candidate()
    {
        return nullptr;
    }
    void* mesh_get_parent_monitor_config()
    {
        return nullptr;
    }
    int mesh_get_rssi_threshold()
    {
        return -127;
    }
    int mesh_set_ie_crypto_config(void*)
    {
        return 0;
    }
    int mesh_set_parent_candidate(void*)
    {
        return 0;
    }
    int mesh_set_parent_monitor_config(void*)
    {
        return 0;
    }
    int mesh_set_rssi_threshold(int)
    {
        return 0;
    }

    // FTM calibration compensation placeholders (FTM disabled in featureCaps).
    std::int32_t est_PHY_INIT_FTM_COMP_20_20D_MHZ = 0;
    std::int32_t est_PHY_INIT_FTM_COMP_20_20D_MHZ_DIS = 0;
    std::int32_t est_PHY_INIT_FTM_COMP_20_20U_MHZ = 0;
    std::int32_t est_PHY_INIT_FTM_COMP_20_20U_MHZ_DIS = 0;
    std::int32_t est_PHY_INIT_FTM_COMP_20_40D_MHZ = 0;
    std::int32_t est_PHY_INIT_FTM_COMP_20_40D_MHZ_DIS = 0;
    std::int32_t est_PHY_INIT_FTM_COMP_20_40U_MHZ = 0;
    std::int32_t est_PHY_INIT_FTM_COMP_20_40U_MHZ_DIS = 0;
    std::int32_t est_PHY_INIT_FTM_COMP_40_40D_MHZ = 0;
    std::int32_t est_PHY_INIT_FTM_COMP_40_40D_MHZ_DIS = 0;
    std::int32_t est_PHY_INIT_FTM_COMP_40_40U_MHZ = 0;
    std::int32_t est_PHY_INIT_FTM_COMP_40_40U_MHZ_DIS = 0;
    std::int32_t est_PHY_RESP_FTM_COMP_20_20D_MHZ = 0;
    std::int32_t est_PHY_RESP_FTM_COMP_20_20D_MHZ_DIS = 0;
    std::int32_t est_PHY_RESP_FTM_COMP_20_20U_MHZ = 0;
    std::int32_t est_PHY_RESP_FTM_COMP_20_20U_MHZ_DIS = 0;
    std::int32_t est_PHY_RESP_FTM_COMP_20_40D_MHZ = 0;
    std::int32_t est_PHY_RESP_FTM_COMP_20_40D_MHZ_DIS = 0;
    std::int32_t est_PHY_RESP_FTM_COMP_20_40U_MHZ = 0;
    std::int32_t est_PHY_RESP_FTM_COMP_20_40U_MHZ_DIS = 0;
    std::int32_t est_PHY_RESP_FTM_COMP_40_40D_MHZ = 0;
    std::int32_t est_PHY_RESP_FTM_COMP_40_40D_MHZ_DIS = 0;
    std::int32_t est_PHY_RESP_FTM_COMP_40_40U_MHZ = 0;
    std::int32_t est_PHY_RESP_FTM_COMP_40_40U_MHZ_DIS = 0;
}
#endif

foundation::Status Esp32S3WifiBlobBridge::Initialize(const EspWifiInitConfig& config) noexcept
{
    if (config.osiFuncs == nullptr || config.osiFuncs->version != kEspWifiOsAdapterVersion ||
        config.osiFuncs->magic != kEspWifiOsAdapterMagic || config.magic != kEspWifiInitConfigMagic)
    {
        return foundation::StatusCode::InvalidArgument;
    }

    m_rxRing.Clear();
    m_txRing.Clear();
    m_rxFrames = 0U;
    m_txFrames = 0U;
    g_activeBridge = this;

#if defined(GEARBOX_TARGET_ESP32S3)
    const auto phySt = InitEsp32S3RadioPhy();
    if (!phySt.is_ok())
    {
        return phySt;
    }
    if (esp_wifi_init_internal(&config) != 0)
    {
        return foundation::StatusCode::HardwareFault;
    }
    if (esp_wifi_internal_reg_rxcb(static_cast<int>(kEspWifiIfSta),
                                   &Esp32S3WifiBlobBridge::OnDriverStaRx) != 0)
    {
        return foundation::StatusCode::HardwareFault;
    }
    // Keep WPA internal symbols anchored for real WPA2-PSK key installation.
    static const std::uint8_t kZeroWpaCb[16]{};
    static_cast<void>(&esp_wifi_register_wpa_cb_internal);
    static_cast<void>(&esp_wifi_set_sta_key_internal);
    static_cast<void>(&esp_wifi_auth_done_internal);
    static_cast<void>(kZeroWpaCb);
#else
    if (!InitEsp32S3RadioPhy().is_ok())
    {
        return foundation::StatusCode::HardwareFault;
    }
#endif

    m_initialized = true;
    return foundation::Status::ok();
}

foundation::Status
Esp32S3WifiBlobBridge::TransmitFrame(std::span<const std::uint8_t> ethFrame) noexcept
{
    if (!m_initialized)
    {
        return foundation::StatusCode::InvalidState;
    }
    if (ethFrame.empty() || ethFrame.size() > WifiBlobFrameSlot::kMaxFrameBytes)
    {
        return foundation::StatusCode::InvalidArgument;
    }

#if defined(GEARBOX_TARGET_ESP32S3)
    void* raw = const_cast<std::uint8_t*>(ethFrame.data());
    if (esp_wifi_internal_tx(static_cast<int>(kEspWifiIfSta), raw,
                             static_cast<std::uint16_t>(ethFrame.size())) != 0)
    {
        return foundation::StatusCode::InputOutputError;
    }
#else
    if (!m_txRing.Push(ethFrame))
    {
        return foundation::StatusCode::QueueFull;
    }
#endif

    ++m_txFrames;
    return foundation::Status::ok();
}

std::size_t Esp32S3WifiBlobBridge::DrainRxToNetif(NetifRxSink sink, void* ctx) noexcept
{
    if (sink == nullptr)
    {
        return 0U;
    }
    std::size_t drained = 0U;
    for (;;)
    {
        const std::size_t len = m_rxRing.Pop(m_drainScratch);
        if (len == 0U)
        {
            break;
        }
        sink(ctx, std::span<const std::uint8_t>{m_drainScratch.data(), len});
        ++drained;
    }
    return drained;
}

bool Esp32S3WifiBlobBridge::InjectRxFrameForTest(std::span<const std::uint8_t> ethFrame) noexcept
{
    if (!m_rxRing.Push(ethFrame))
    {
        return false;
    }
    ++m_rxFrames;
    return true;
}

std::size_t Esp32S3WifiBlobBridge::PopLoopbackTxForTest(std::span<std::uint8_t> outFrame) noexcept
{
    return m_txRing.Pop(outFrame);
}

int Esp32S3WifiBlobBridge::OnDriverStaRx(void* buffer, std::uint16_t len, void* eb) noexcept
{
    if (g_activeBridge != nullptr && buffer != nullptr && len > 0U)
    {
        const auto frame =
            std::span<const std::uint8_t>{static_cast<const std::uint8_t*>(buffer), len};
        if (g_activeBridge->m_rxRing.Push(frame))
        {
            ++g_activeBridge->m_rxFrames;
        }
    }
#if defined(GEARBOX_TARGET_ESP32S3)
    if (eb != nullptr)
    {
        esp_wifi_internal_free_rx_buffer(eb);
    }
#else
    static_cast<void>(eb);
#endif
    return 0;
}

} // namespace gbx::hardware::realizations
