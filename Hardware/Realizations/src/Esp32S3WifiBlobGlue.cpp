/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Hardware Realizations (World0)
 * Module: GbxHardwareRealizations
 * File:   Esp32S3WifiBlobGlue.cpp
 *
 * Links Gearbox6's SPSC Ethernet II netif bridge and WPA2-PSK supplicant to
 * Espressif's Apache-2.0 `libnet80211.a` internal entrypoints on ESP32-S3,
 * with a deterministic loopback STA state machine on Host.
 */

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Hardware/Realizations/Esp32S3WifiBlobOsiV9.hpp"
#include "gbx/Hardware/Realizations/Esp32S3Wpa2PskSupplicant.hpp"
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
extern "C" void GbxWifiDiagLog(const char* msg) noexcept;
extern "C" void GbxWifiDiagLogRc(const char* tag, int rc) noexcept;
#endif

namespace gbx::hardware::realizations
{
namespace
{
Esp32S3WifiBlobBridge* g_activeBridge = nullptr;

// clang-format off
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
constexpr int kEspWifiModeSta = 1, kEspWifiPsNone = 0;
constexpr std::uint8_t kEspWifiAppieWpa = 3U, kEspWifiAppieAssoc = 1U;
constexpr std::uint32_t kKeyFlagRx = 0x04U, kKeyFlagTx = 0x08U;
constexpr std::uint32_t kKeyFlagGroup = 0x10U, kKeyFlagPairwise = 0x20U;
constexpr std::uint32_t kWpaPbkdf2Iters = 4096U;
constexpr std::array<std::uint8_t, 22> kWpa2RsnIe{
    0x30U, 0x14U, 0x01U, 0x00U, 0x00U, 0x0FU, 0xACU, 0x04U, 0x01U, 0x00U, 0x00U,
    0x0FU, 0xACU, 0x04U, 0x01U, 0x00U, 0x00U, 0x0FU, 0xACU, 0x02U, 0x00U, 0x00U,
};
// clang-format on

struct WifiConfigStaWire
{
    std::array<std::uint8_t, 32> ssid{};
    std::array<std::uint8_t, 64> password{};
    std::array<std::uint8_t, 88> reserved{};
};
static_assert(sizeof(WifiConfigStaWire) == 184U, "wifi_config_t must be 184 bytes on ESP32-S3");

extern "C"
{
    using WifiRxCb = int (*)(void* buffer, std::uint16_t len, void* eb);
    int esp_wifi_init_internal(const EspWifiInitConfig* config);
    int esp_wifi_set_mode(int mode);
    int esp_wifi_set_config(int ifx, const void* conf);
    int esp_wifi_set_ps(int type);
    int esp_wifi_start();
    int esp_wifi_stop();
    int esp_wifi_connect_internal();
    int esp_wifi_sta_connect_internal(const std::uint8_t* bssid);
    int esp_wifi_enable_sta_privacy_internal();
    int esp_wifi_sta_prof_is_wpa_internal();
    int esp_wifi_disconnect_internal();
    int esp_wifi_get_mac(int ifx, std::uint8_t mac[6]);
    int esp_wifi_internal_reg_rxcb(int ifx, WifiRxCb fn);
    int esp_wifi_internal_tx(int ifx, void* buffer, std::uint16_t len);
    void esp_wifi_internal_free_rx_buffer(void* buffer);
    int esp_wifi_register_wpa_cb_internal(const void* cb);
    using WifiEapolTxDoneCb = void (*)(const std::uint8_t* buf, std::size_t len, int status);
    int esp_wifi_register_eapol_txdonecb_internal(WifiEapolTxDoneCb fn);
    int esp_wifi_set_sta_key_internal(int alg, const std::uint8_t* addr, int keyIdx, int setTx,
                                      const std::uint8_t* seq, std::size_t seqLen,
                                      const std::uint8_t* key, std::size_t keyLen,
                                      std::uint32_t keyFlag);
    int esp_wifi_auth_done_internal();
    int esp_wifi_set_appie_internal(std::uint8_t type, const std::uint8_t* ie, std::uint16_t len, std::uint8_t flag);
    int esp_wifi_unset_appie_internal(std::uint8_t type);
    extern std::uint32_t g_log_level;
}

// clang-format off
Esp32S3Wpa2PskSupplicant g_wpaSupplicant{};
std::array<std::uint8_t, 176> g_eapolTxScratch{};

int WpaInstallStaKey(void*, std::uint8_t alg, const std::uint8_t* addr, int keyIdx, int setTx,
                     const std::uint8_t* seq, std::size_t seqLen, const std::uint8_t* key,
                     std::size_t keyLen) noexcept
{
    std::array<std::uint8_t, 8> seqBuf{};
    if (seq != nullptr && seqLen > 0U)
        std::memcpy(seqBuf.data(), seq, (seqLen < seqBuf.size()) ? seqLen : seqBuf.size());
    std::array<std::uint8_t, 6> addrBuf{};
    if (addr != nullptr) std::memcpy(addrBuf.data(), addr, addrBuf.size());
    const std::uint32_t flag =
        (setTx != 0) ? (kKeyFlagPairwise | kKeyFlagTx | kKeyFlagRx) : (kKeyFlagGroup | kKeyFlagRx);
    const int rc = esp_wifi_set_sta_key_internal(static_cast<int>(alg), addrBuf.data(), keyIdx,
                                                 setTx, seqBuf.data(), seqBuf.size(), key, keyLen, flag);
    return rc;
}
int WpaAuthDone(void*) noexcept {
    const int rc = esp_wifi_auth_done_internal();
    if (g_activeBridge != nullptr) { g_activeBridge->MarkStaConnected(true, -55); }
    return rc;
}
bool WpaStaInit() noexcept { g_wpaSupplicant.SetCallbacks({nullptr, &WpaInstallStaKey, &WpaAuthDone}); return true; }
bool WpaStaDeinit() noexcept { g_wpaSupplicant.Reset(); return true; }
int WpaNoopInt() noexcept { return 0; }
void WpaEapolTxDone(const std::uint8_t*, std::size_t, int) noexcept
{
    if (g_wpaSupplicant.HasPendingKeyInstall()) g_wpaSupplicant.CommitPendingKeys();
}
int WpaStaConnect(std::uint8_t* bssid) noexcept {
    if (bssid == nullptr) return -1;
    if (g_activeBridge != nullptr && !g_activeBridge->ConfiguredPassphrase().empty()) {
        static_cast<void>(esp_wifi_enable_sta_privacy_internal());
        const int isWpa = esp_wifi_sta_prof_is_wpa_internal();
        const std::uint8_t setSlot = (isWpa != 0) ? kEspWifiAppieWpa : kEspWifiAppieAssoc;
        const std::uint8_t clrSlot = (isWpa != 0) ? kEspWifiAppieAssoc : kEspWifiAppieWpa;
        static_cast<void>(esp_wifi_set_appie_internal(setSlot, kWpa2RsnIe.data(), static_cast<std::uint16_t>(kWpa2RsnIe.size()), 0U));
        static_cast<void>(esp_wifi_unset_appie_internal(clrSlot));
    } else {
        static_cast<void>(esp_wifi_unset_appie_internal(kEspWifiAppieWpa));
        static_cast<void>(esp_wifi_unset_appie_internal(kEspWifiAppieAssoc));
    }
    return esp_wifi_sta_connect_internal(bssid);
}
void WpaStaConnCb(std::uint8_t*) noexcept {
    if (g_activeBridge != nullptr && g_activeBridge->ConfiguredPassphrase().empty()) { g_activeBridge->MarkStaConnected(true, -55); }
}
void WpaStaDiscCb(std::uint8_t r) noexcept { GbxWifiDiagLogRc("[WiFi] disc rc=", r); g_wpaSupplicant.Reset(); if (g_activeBridge != nullptr) { g_activeBridge->MarkStaConnected(false, 0); } }
// clang-format on

int WpaStaRxEapol(std::uint8_t* srcAddr, std::uint8_t* buf, std::uint32_t len) noexcept
{
    if (g_activeBridge == nullptr || srcAddr == nullptr || buf == nullptr || len == 0U)
    {
        return -1;
    }
    if (g_wpaSupplicant.State() == Wpa2SupplicantState::Idle)
    {
        std::array<std::uint8_t, 6> mac{};
        static_cast<void>(esp_wifi_get_mac(static_cast<int>(kEspWifiIfSta), mac.data()));
        g_activeBridge->SetStaMac(mac);
        Wpa2PskConfig cfg{};
        cfg.staMac = mac;
        cfg.rsnIe = kWpa2RsnIe;
        std::memcpy(cfg.bssid.data(), srcAddr, cfg.bssid.size());
        const auto* osi = GetWifiOsiFuncsV9();
        if (osi == nullptr || osi->getRandom == nullptr ||
            osi->getRandom(cfg.snonce.data(), cfg.snonce.size()) != 0)
        {
            return -1;
        }
        const auto pw = g_activeBridge->ConfiguredPassphrase();
        const auto ssid = g_activeBridge->ConfiguredSsid();
        const std::span<const std::uint8_t> pwS{reinterpret_cast<const std::uint8_t*>(pw.data()),
                                                pw.size()};
        const std::span<const std::uint8_t> ssidS{
            reinterpret_cast<const std::uint8_t*>(ssid.data()), ssid.size()};
        if (!Esp32S3Wpa2PskSupplicant::Pbkdf2Sha1(pwS, ssidS, kWpaPbkdf2Iters, cfg.pmk).is_ok() ||
            !g_wpaSupplicant.BeginHandshake(cfg).is_ok())
        {
            return -1;
        }
    }
    std::size_t replyLen = 0U;
    std::span<std::uint8_t> body{g_eapolTxScratch.data() + 14U, g_eapolTxScratch.size() - 14U};
    const auto st = g_wpaSupplicant.ProcessEapolKey({buf, len}, body, replyLen, true);
    if (!st.is_ok())
        return -1;
    if (replyLen == 0U)
        return 0;
    std::memcpy(g_eapolTxScratch.data(), srcAddr, 6U);
    std::memcpy(g_eapolTxScratch.data() + 6U, g_activeBridge->StaMac().data(), 6U);
    g_eapolTxScratch[12] = 0x88U;
    g_eapolTxScratch[13] = 0x8EU;
    return esp_wifi_internal_tx(static_cast<int>(kEspWifiIfSta), g_eapolTxScratch.data(),
                                static_cast<std::uint16_t>(14U + replyLen));
}

// Verified offsets inside libnet80211.a (`g_ic + 0x1b4`); +72/+76 stay null (WPA3 off).
struct alignas(4) EspWpaFuncsTable
{
    bool (*staInit)();
    bool (*staDeinit)();
    int (*staConnect)(std::uint8_t* bssid);
    void (*staConnectedCb)(std::uint8_t* bssid);
    void (*staDisconnectedCb)(std::uint8_t reason);
    int (*staRxEapol)(std::uint8_t* srcAddr, std::uint8_t* buf, std::uint32_t len);
    std::array<void*, 3> gap18{};
    int (*nodeJoinA)();
    int (*nodeRemove)();
    int (*beaconIeA)();
    int (*hostapInput)();
    int (*nodeJoinB)();
    void* gap38{};
    int (*wpaParseWpaIe)(const std::uint8_t* ie, std::size_t len, void* data);
    std::array<void*, 6> gap40{};
    int (*staClearConfig)();
    int (*staDhParam)();
    int (*staRecvAssoc)();
    int (*staLeaveOrRetry)();
    std::array<void*, 2> gap68{};
};
// clang-format off
static_assert(offsetof(EspWpaFuncsTable, staRxEapol) == 0x14U && offsetof(EspWpaFuncsTable, nodeJoinA) == 0x24U, "wpa offsets A");
static_assert(offsetof(EspWpaFuncsTable, nodeRemove) == 0x28U && offsetof(EspWpaFuncsTable, nodeJoinB) == 0x34U, "wpa offsets B");
static_assert(offsetof(EspWpaFuncsTable, staClearConfig) == 0x58U && offsetof(EspWpaFuncsTable, staDhParam) == 0x5CU && offsetof(EspWpaFuncsTable, wpaParseWpaIe) == 0x3CU, "wpa offsets D");
static_assert(offsetof(EspWpaFuncsTable, staRecvAssoc) == 0x60U && offsetof(EspWpaFuncsTable, staLeaveOrRetry) == 0x64U, "wpa offsets C");
constexpr EspWpaFuncsTable kWpaFuncs{
    &WpaStaInit, &WpaStaDeinit, &WpaStaConnect, &WpaStaConnCb, &WpaStaDiscCb, &WpaStaRxEapol,
    {}, &WpaNoopInt, &WpaNoopInt, &WpaNoopInt, &WpaNoopInt, &WpaNoopInt, nullptr,
    &Esp32S3Wpa2PskSupplicant::ParseWpaRsnIe, {},
    &WpaNoopInt, &WpaNoopInt, &WpaNoopInt, &WpaNoopInt, {},
}; // clang-format on
#endif
} // namespace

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
    m_staState = WifiStaState::Idle;
    g_activeBridge = this;
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
    // Zero ESP32-S3 ROM Wi-Fi/PP/Net80211 BSS (not covered by kernel ZeroBss()).
    auto zeroRom = [](std::uintptr_t s, std::uintptr_t e) noexcept {
        for (auto* p = reinterpret_cast<volatile std::uint32_t*>(s); reinterpret_cast<std::uintptr_t>(p) < e; ++p) *p = 0U;
    };
    zeroRom(0x3FCEF838U, 0x3FCEF958U);
    zeroRom(0x3FF1EE50U, 0x3FF1EE60U);
    asm volatile("memw" ::: "memory");
#endif
    if (const auto phySt = InitEsp32S3RadioPhy(); !phySt.is_ok()) return phySt;
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
    if (const int initRc = esp_wifi_init_internal(&config); initRc != 0)
    {
        GbxWifiDiagLogRc("[WiFi] init_int rc=", initRc);
        m_staState = WifiStaState::Error;
        return foundation::StatusCode::HardwareFault;
    }
    g_log_level = 2U;
    if (const int rxRc = esp_wifi_internal_reg_rxcb(static_cast<int>(kEspWifiIfSta), &Esp32S3WifiBlobBridge::OnDriverStaRx); rxRc != 0)
    {
        GbxWifiDiagLogRc("[WiFi] rxcb rc=", rxRc);
        m_staState = WifiStaState::Error;
        return foundation::StatusCode::HardwareFault;
    }
    static_cast<void>(esp_wifi_register_wpa_cb_internal(&kWpaFuncs));
    static_cast<void>(esp_wifi_register_eapol_txdonecb_internal(&WpaEapolTxDone));
    GbxWifiDiagLog("[WiFi] init_ok");
#endif
    m_initialized = true;
    return foundation::Status::ok();
}
foundation::Status Esp32S3WifiBlobBridge::StartSta(std::string_view ssid,
                                                   std::string_view passphrase) noexcept
{
    if (!m_initialized || !StoreStaCredentials(ssid, passphrase))
        return m_initialized ? foundation::StatusCode::InvalidArgument
                             : foundation::StatusCode::InvalidState;
    m_rxRing.Clear(), m_txRing.Clear();
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
    WifiConfigStaWire cfg{};
    std::memcpy(cfg.ssid.data(), ssid.data(), ssid.size());
    if (!passphrase.empty())
        std::memcpy(cfg.password.data(), passphrase.data(), passphrase.size());
    if (m_staState != WifiStaState::Idle && m_staState != WifiStaState::Disconnected)
        static_cast<void>(esp_wifi_disconnect_internal()), g_wpaSupplicant.Reset();
    const int mRc = esp_wifi_set_mode(kEspWifiModeSta), cRc = (mRc == 0) ? esp_wifi_set_config(static_cast<int>(kEspWifiIfSta), &cfg) : mRc;
    const int pRc = (cRc == 0) ? esp_wifi_set_ps(kEspWifiPsNone) : cRc, sRc = (pRc == 0) ? esp_wifi_start() : pRc;
    if (sRc == 0) static_cast<void>(esp_wifi_get_mac(static_cast<int>(kEspWifiIfSta), m_staMac.data()));
    const int cnRc = (sRc == 0) ? esp_wifi_connect_internal() : sRc;
    if (cnRc != 0) { GbxWifiDiagLogRc("[WiFi] sta fail rc=", cnRc); m_staState = WifiStaState::Error; return foundation::StatusCode::HardwareFault; }
    m_staState = WifiStaState::Connecting;
#else
    m_staState = WifiStaState::Associated;
    m_rssiDbm = -52;
#endif
    return foundation::Status::ok();
}
foundation::Status Esp32S3WifiBlobBridge::DisconnectSta() noexcept
{
    if (!m_initialized) return foundation::StatusCode::InvalidState;
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
    static_cast<void>(esp_wifi_disconnect_internal());
    static_cast<void>(esp_wifi_stop());
    g_wpaSupplicant.Reset();
#endif
    m_rxRing.Clear();
    m_txRing.Clear();
    m_rssiDbm = 0;
    m_staState = WifiStaState::Disconnected;
    return foundation::Status::ok();
}
foundation::Status Esp32S3WifiBlobBridge::TransmitFrame(std::span<const std::uint8_t> ethFrame) noexcept
{
    if (!m_initialized || ethFrame.empty() || ethFrame.size() > WifiBlobFrameSlot::kMaxFrameBytes)
        return m_initialized ? foundation::StatusCode::InvalidArgument : foundation::StatusCode::InvalidState;
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
    if (esp_wifi_internal_tx(static_cast<int>(kEspWifiIfSta), const_cast<std::uint8_t*>(ethFrame.data()),
                             static_cast<std::uint16_t>(ethFrame.size())) != 0)
        return foundation::StatusCode::InputOutputError;
#else
    if (!m_txRing.Push(ethFrame)) return foundation::StatusCode::QueueFull;
#endif
    ++m_txFrames;
    return foundation::Status::ok();
}
int Esp32S3WifiBlobBridge::OnDriverStaRx(void* buffer, std::uint16_t len, void* eb) noexcept
{
    if (g_activeBridge != nullptr && buffer != nullptr && len > 0U)
        if (g_activeBridge->m_rxRing.Push({static_cast<const std::uint8_t*>(buffer), len})) ++g_activeBridge->m_rxFrames;
#if defined(GEARBOX_TARGET_ESP32S3) && defined(__XTENSA__)
    if (eb != nullptr) esp_wifi_internal_free_rx_buffer(eb);
#else
    static_cast<void>(eb);
#endif
    return 0;
}
} // namespace gbx::hardware::realizations
