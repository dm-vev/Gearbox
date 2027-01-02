/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostRadioGnssBridge.hpp
 *
 * Simulated NMEA-0183 GNSS receiver (`$GPGGA` + `$GPRMC` fed into the real
 * `Esp32S3GnssUartDriver` -> `NavigationBroker` pipeline) and non-blocking UDP
 * multicast LoRa ether (`239.255.77.6:4403`) enabling live cross-instance
 * MeshCore/Meshtastic communication between multiple `gbx_sim` processes.
 */

#pragma once

#include <cstdint>

#include "TDeckLiveServices.hpp"
#include "TDeckRadioAudioPump.hpp"

namespace gbx::simulator
{

/// @brief Runtime configuration for simulated GNSS and UDP LoRa ether.
struct HostRadioGnssConfig
{
    bool gpsEnabled{true};
    double gpsLatDeg{55.7558};
    double gpsLonDeg{37.6173};
    std::int32_t gpsAltMm{156000};
    std::uint16_t loraUdpPort{4403U};
};

/// @brief Feeds NMEA fixes into `Esp32S3GnssUartDriver` and bridges `VirtualLoraPipe` over UDP.
class HostRadioGnssBridge
{
public:
    static constexpr const char* kMulticastGroup = "239.255.77.6";
    static constexpr std::uint16_t kDefaultLoraUdpPort = 4403U;

    HostRadioGnssBridge() noexcept = default;
    ~HostRadioGnssBridge() noexcept;
    HostRadioGnssBridge(const HostRadioGnssBridge&) = delete;
    HostRadioGnssBridge& operator=(const HostRadioGnssBridge&) = delete;

    void Start(const HostRadioGnssConfig& cfg, system_image::TDeckLiveServices& services,
               system_image::TDeckRadioAudioPump* radioAudio) noexcept;
    void Stop() noexcept;
    void Tick(std::uint64_t nowMs, std::int64_t utcUnixSeconds) noexcept;

    void SetGpsEnabled(bool enabled) noexcept { m_cfg.gpsEnabled = enabled; }
    [[nodiscard]] bool IsGpsEnabled() const noexcept { return m_cfg.gpsEnabled; }
    void SetGpsPosition(double latDeg, double lonDeg) noexcept;

    [[nodiscard]] bool IsLoraUdpOpen() const noexcept { return m_loraSockFd >= 0; }
    [[nodiscard]] std::uint32_t InstanceTag() const noexcept { return m_instanceTag; }
    [[nodiscard]] std::uint64_t GpsSentencesInjected() const noexcept
    {
        return m_gpsSentencesInjected;
    }
    [[nodiscard]] std::uint64_t LoraUdpTxCount() const noexcept { return m_loraUdpTxCount; }
    [[nodiscard]] std::uint64_t LoraUdpRxCount() const noexcept { return m_loraUdpRxCount; }

private:
    bool OpenLoraMulticast(std::uint16_t port) noexcept;
    void InjectNmeaFix(std::int64_t utcUnixSeconds) noexcept;
    void PumpLoraUdp() noexcept;

    HostRadioGnssConfig m_cfg{};
    system_image::TDeckLiveServices* m_services{nullptr};
    system_image::TDeckRadioAudioPump* m_radioAudio{nullptr};
    std::uint8_t m_udpEndpoint{0xFFU};
    int m_loraSockFd{-1};
    std::uint32_t m_instanceTag{0U};
    std::uint64_t m_lastGpsInjectMs{0ULL};
    std::uint64_t m_gpsSentencesInjected{0ULL};
    std::uint64_t m_loraUdpTxCount{0ULL};
    std::uint64_t m_loraUdpRxCount{0ULL};
};

} // namespace gbx::simulator
