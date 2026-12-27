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
    int register_chipv7_phy(const void* initData, void* calData, int calMode, int version);
    int esp_wifi_set_mode(int mode);
    int esp_wifi_start();
    int esp_wifi_scan_start(const void* config, bool block);
    int esp_wifi_scan_stop();
    int esp_wifi_scan_get_ap_num(std::uint16_t* number);
    int esp_wifi_scan_get_ap_record(void* apRecord);
}
#endif

} // namespace

#if defined(GEARBOX_TARGET_ESP32S3)
namespace
{

std::uint32_t g_phySavedIrq = 0U;
std::uint32_t g_phyCritDepth = 0U;
alignas(4) std::array<std::uint8_t, 2048> g_phyCalData{};
char* g_strtokCursor = nullptr;

int HexNibble(char ch) noexcept
{
    if (ch >= '0' && ch <= '9')
    {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f')
    {
        return (ch - 'a') + 10;
    }
    if (ch >= 'A' && ch <= 'F')
    {
        return (ch - 'A') + 10;
    }
    return -1;
}

bool CharInSet(char ch, const char* set) noexcept
{
    for (const char* p = set; *p != '\0'; ++p)
    {
        if (*p == ch)
        {
            return true;
        }
    }
    return false;
}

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

    int net80211_printf(const char* /*fmt*/, ...)
    {
        return 0;
    }
    int pp_printf(const char* /*fmt*/, ...)
    {
        return 0;
    }
    int phy_printf(const char* /*fmt*/, ...)
    {
        return 0;
    }
    void coex_pti_print() {}
    int puts(const char* /*str*/)
    {
        return 0;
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

    char* strtok(char* str, const char* delim)
    {
        if (str != nullptr)
        {
            g_strtokCursor = str;
        }
        if (g_strtokCursor == nullptr || delim == nullptr)
        {
            return nullptr;
        }
        while (*g_strtokCursor != '\0' && CharInSet(*g_strtokCursor, delim))
        {
            ++g_strtokCursor;
        }
        if (*g_strtokCursor == '\0')
        {
            g_strtokCursor = nullptr;
            return nullptr;
        }
        char* start = g_strtokCursor;
        while (*g_strtokCursor != '\0' && !CharInSet(*g_strtokCursor, delim))
        {
            ++g_strtokCursor;
        }
        if (*g_strtokCursor != '\0')
        {
            *g_strtokCursor = '\0';
            ++g_strtokCursor;
        }
        else
        {
            g_strtokCursor = nullptr;
        }
        return start;
    }

    int hexstr2bin(const char* hex, std::uint8_t* buf, std::size_t len)
    {
        if (hex == nullptr || buf == nullptr)
        {
            return -1;
        }
        for (std::size_t i = 0U; i < len; ++i)
        {
            const int hi = HexNibble(hex[i * 2U]);
            const int lo = HexNibble(hex[(i * 2U) + 1U]);
            if (hi < 0 || lo < 0)
            {
                return -1;
            }
            buf[i] = static_cast<std::uint8_t>((hi << 4) | lo);
        }
        return 0;
    }

} // extern "C"
#endif

foundation::Status InitEsp32S3RadioPhy() noexcept
{
#if defined(GEARBOX_TARGET_ESP32S3)
    blob_osi_detail::BlobPhyEnable();
    blob_osi_detail::BlobWifiClockEnable();
    const int rc =
        register_chipv7_phy(kDefaultEsp32S3PhyInitData.data(), g_phyCalData.data(), 0, 1);
    return (rc == 0) ? foundation::Status::ok() : foundation::StatusCode::HardwareFault;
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
    const auto rssi = static_cast<std::int8_t>(rawRec[41U]);
    for (std::size_t j = 0U; j < outCount; ++j)
    {
        if (std::string_view{out[j].ssid.data(), out[j].ssidLength} == ssidView)
        {
            if (rssi > out[j].rssiDbm)
            {
                out[j].rssiDbm = rssi;
                out[j].channel = rawRec[39U];
                out[j].authMode = rawRec[44U];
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
        dst.authMode = rawRec[44U];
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
        const auto initSt = Initialize(BuildDefaultWifiInitConfig());
        if (!initSt.is_ok())
        {
            return initSt;
        }
    }
    if (m_staState == WifiStaState::Idle || m_staState == WifiStaState::Disconnected)
    {
        if (esp_wifi_set_mode(1) != 0 || esp_wifi_start() != 0)
        {
            return foundation::StatusCode::HardwareFault;
        }
    }
    if (esp_wifi_scan_start(nullptr, true) != 0)
    {
        static_cast<void>(esp_wifi_scan_stop());
        return foundation::StatusCode::HardwareFault;
    }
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
