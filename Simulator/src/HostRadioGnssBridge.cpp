/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostRadioGnssBridge.cpp
 *
 * Checksummed NMEA-0183 `$GPGGA`/`$GPRMC` generator and non-blocking loopback
 * UDP multicast LoRa ether with `"GBU1"` self-echo filtering and `"GBLP"` CRC-32.
 */

#include "gbx/Simulator/HostRadioGnssBridge.hpp"

#include <arpa/inet.h>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace gbx::simulator
{
namespace
{

namespace mesh_svc = gbx::environment::mesh_radio_service;

constexpr std::size_t kEnvelopeBytes = 8U;
constexpr std::array<std::uint8_t, 4U> kEnvelopeMagic{{'G', 'B', 'U', '1'}};

std::size_t AppendNmeaChecksum(char* buf, std::size_t bodyLen, std::size_t cap) noexcept
{
    std::uint8_t xorSum = 0U;
    for (std::size_t i = 1U; i < bodyLen; ++i)
    {
        xorSum ^= static_cast<std::uint8_t>(buf[i]);
    }
    const int tail = std::snprintf(buf + bodyLen, cap - bodyLen, "*%02X\r\n", xorSum);
    return (tail > 0) ? (bodyLen + static_cast<std::size_t>(tail)) : 0U;
}

void DegToNmeaCoord(double deg, bool isLat, int& outDegMinInt, int& outFrac4,
                    char& outHemi) noexcept
{
    outHemi = isLat ? ((deg >= 0.0) ? 'N' : 'S') : ((deg >= 0.0) ? 'E' : 'W');
    const double absDeg = std::fabs(deg);
    const int wholeDeg = static_cast<int>(absDeg);
    const double minutes = (absDeg - static_cast<double>(wholeDeg)) * 60.0;
    const int wholeMin = static_cast<int>(minutes);
    outDegMinInt = (wholeDeg * 100) + wholeMin;
    outFrac4 = static_cast<int>(std::llround((minutes - static_cast<double>(wholeMin)) * 10000.0));
    if (outFrac4 >= 10000)
    {
        outFrac4 = 9999;
    }
}

std::size_t FormatNmeaGga(const HostRadioGnssConfig& cfg, const struct tm& utcTm,
                          std::span<char> out) noexcept
{
    int latDm = 0;
    int latF = 0;
    int lonDm = 0;
    int lonF = 0;
    char latH = 'N';
    char lonH = 'E';
    DegToNmeaCoord(cfg.gpsLatDeg, true, latDm, latF, latH);
    DegToNmeaCoord(cfg.gpsLonDeg, false, lonDm, lonF, lonH);
    const int altM = cfg.gpsAltMm / 1000;
    const int n = std::snprintf(
        out.data(), out.size() - 8U,
        "$GPGGA,%02d%02d%02d.00,%04d.%04d,%c,%05d.%04d,%c,1,09,0.9,%d.0,M,0.0,M,,", utcTm.tm_hour,
        utcTm.tm_min, utcTm.tm_sec, latDm, latF, latH, lonDm, lonF, lonH, altM);
    return (n > 0) ? AppendNmeaChecksum(out.data(), static_cast<std::size_t>(n), out.size()) : 0U;
}

std::size_t FormatNmeaRmc(const HostRadioGnssConfig& cfg, const struct tm& utcTm,
                          std::span<char> out) noexcept
{
    int latDm = 0;
    int latF = 0;
    int lonDm = 0;
    int lonF = 0;
    char latH = 'N';
    char lonH = 'E';
    DegToNmeaCoord(cfg.gpsLatDeg, true, latDm, latF, latH);
    DegToNmeaCoord(cfg.gpsLonDeg, false, lonDm, lonF, lonH);
    const int yr = (utcTm.tm_year >= 100) ? (utcTm.tm_year - 100) : 26;
    const int n =
        std::snprintf(out.data(), out.size() - 8U,
                      "$GPRMC,%02d%02d%02d.00,A,%04d.%04d,%c,%05d.%04d,%c,0.0,0.0,%02d%02d%02d,,,A",
                      utcTm.tm_hour, utcTm.tm_min, utcTm.tm_sec, latDm, latF, latH, lonDm, lonF,
                      lonH, utcTm.tm_mday, utcTm.tm_mon + 1, yr);
    return (n > 0) ? AppendNmeaChecksum(out.data(), static_cast<std::size_t>(n), out.size()) : 0U;
}

} // namespace

HostRadioGnssBridge::~HostRadioGnssBridge() noexcept
{
    Stop();
}

void HostRadioGnssBridge::Start(const HostRadioGnssConfig& cfg,
                                system_image::TDeckLiveServices& services,
                                system_image::TDeckRadioAudioPump* radioAudio) noexcept
{
    Stop();
    m_cfg = cfg;
    m_services = &services;
    m_radioAudio = radioAudio;
    m_lastGpsInjectMs = 0ULL;
    m_instanceTag = static_cast<std::uint32_t>(::getpid()) ^
                    static_cast<std::uint32_t>(::time(nullptr) * 2654435761U);
    if (m_instanceTag == 0U)
    {
        m_instanceTag = 0x47425836U;
    }
    if (m_radioAudio != nullptr)
    {
        const auto ep =
            m_radioAudio->LoraPipe().RegisterEndpoint(m_services->Mesh().CurrentRfParams());
        m_udpEndpoint = ep.has_value() ? ep.value() : 0xFFU;
    }
    if (cfg.loraUdpPort != 0U)
    {
        (void)OpenLoraMulticast(cfg.loraUdpPort);
    }
}

void HostRadioGnssBridge::Stop() noexcept
{
    if (m_loraSockFd >= 0)
    {
        (void)::close(m_loraSockFd);
        m_loraSockFd = -1;
    }
    m_udpEndpoint = 0xFFU;
    m_services = nullptr;
    m_radioAudio = nullptr;
}

void HostRadioGnssBridge::SetGpsPosition(double latDeg, double lonDeg) noexcept
{
    m_cfg.gpsLatDeg = latDeg;
    m_cfg.gpsLonDeg = lonDeg;
}

void HostRadioGnssBridge::Tick(std::uint64_t nowMs, std::int64_t utcUnixSeconds) noexcept
{
    if (m_services == nullptr)
    {
        return;
    }
    if (m_cfg.gpsEnabled && (m_lastGpsInjectMs == 0ULL || (nowMs - m_lastGpsInjectMs) >= 1000ULL))
    {
        m_lastGpsInjectMs = nowMs;
        InjectNmeaFix(utcUnixSeconds);
    }
    if (m_loraSockFd >= 0 && m_radioAudio != nullptr && m_udpEndpoint != 0xFFU)
    {
        PumpLoraUdp();
    }
}

bool HostRadioGnssBridge::OpenLoraMulticast(std::uint16_t port) noexcept
{
    const int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0)
    {
        return false;
    }
    int reuse = 1;
    (void)::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
#if defined(SO_REUSEPORT)
    (void)::setsockopt(fd, SOL_SOCKET, SO_REUSEPORT, &reuse, sizeof(reuse));
#endif
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0)
    {
        (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
    struct sockaddr_in bindAddr
    {
    };
    bindAddr.sin_family = AF_INET;
    bindAddr.sin_port = htons(port);
    bindAddr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (::bind(fd, reinterpret_cast<const struct sockaddr*>(&bindAddr), sizeof(bindAddr)) != 0)
    {
        (void)::close(fd);
        return false;
    }
    struct in_addr loopbackIf
    {
    };
    loopbackIf.s_addr = htonl(INADDR_LOOPBACK);
    (void)::setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &loopbackIf, sizeof(loopbackIf));
    unsigned char loopOn = 1U;
    unsigned char ttl = 1U;
    (void)::setsockopt(fd, IPPROTO_IP, IP_MULTICAST_LOOP, &loopOn, sizeof(loopOn));
    (void)::setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
    struct ip_mreq mreq
    {
    };
    (void)::inet_pton(AF_INET, kMulticastGroup, &mreq.imr_multiaddr);
    mreq.imr_interface = loopbackIf;
    if (::setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq)) != 0)
    {
        (void)::close(fd);
        return false;
    }
    m_loraSockFd = fd;
    return true;
}

void HostRadioGnssBridge::InjectNmeaFix(std::int64_t utcUnixSeconds) noexcept
{
    const std::time_t t = static_cast<std::time_t>(utcUnixSeconds);
    struct tm utcTm
    {
    };
    if (::gmtime_r(&t, &utcTm) == nullptr)
    {
        return;
    }
    std::array<char, 128U> line{};
    const std::size_t ggaLen = FormatNmeaGga(m_cfg, utcTm, line);
    if (ggaLen > 0U)
    {
        m_services->Gnss().EnqueueRxBytes(std::span<const std::uint8_t>{
            reinterpret_cast<const std::uint8_t*>(line.data()), ggaLen});
        ++m_gpsSentencesInjected;
    }
    const std::size_t rmcLen = FormatNmeaRmc(m_cfg, utcTm, line);
    if (rmcLen > 0U)
    {
        m_services->Gnss().EnqueueRxBytes(std::span<const std::uint8_t>{
            reinterpret_cast<const std::uint8_t*>(line.data()), rmcLen});
        ++m_gpsSentencesInjected;
    }
}

void HostRadioGnssBridge::PumpLoraUdp() noexcept
{
    auto& pipe = m_radioAudio->LoraPipe();
    (void)pipe.UpdateEndpointRf(m_udpEndpoint, m_services->Mesh().CurrentRfParams());

    struct sockaddr_in mcastDst
    {
    };
    mcastDst.sin_family = AF_INET;
    mcastDst.sin_port = htons(m_cfg.loraUdpPort);
    (void)::inet_pton(AF_INET, kMulticastGroup, &mcastDst.sin_addr);

    std::array<std::uint8_t, kEnvelopeBytes + mesh_svc::VirtualLoraPipe::kMaxUdpDatagramBytes>
        pkt{};
    for (int i = 0; i < 4; ++i)
    {
        mesh_svc::PipeRxFrame txFrame{};
        const auto got = pipe.Receive(m_udpEndpoint, txFrame);
        if (!got.has_value() || !got.value() || txFrame.frameLen == 0U)
        {
            break;
        }
        std::memcpy(pkt.data(), kEnvelopeMagic.data(), kEnvelopeMagic.size());
        std::memcpy(pkt.data() + 4U, &m_instanceTag, sizeof(m_instanceTag));
        const auto enc = mesh_svc::VirtualLoraPipe::EncodeUdpDatagram(
            txFrame.rf, txFrame.DataSpan(), txFrame.rssiDbm, txFrame.snrQuarterDb, txFrame.crcError,
            std::span<std::uint8_t>{pkt.data() + kEnvelopeBytes, pkt.size() - kEnvelopeBytes});
        if (enc.has_value())
        {
            const ssize_t sent =
                ::sendto(m_loraSockFd, pkt.data(), kEnvelopeBytes + enc.value(), MSG_DONTWAIT,
                         reinterpret_cast<const struct sockaddr*>(&mcastDst), sizeof(mcastDst));
            if (sent > 0)
            {
                ++m_loraUdpTxCount;
            }
        }
    }

    for (int i = 0; i < 8; ++i)
    {
        const ssize_t n =
            ::recvfrom(m_loraSockFd, pkt.data(), pkt.size(), MSG_DONTWAIT, nullptr, nullptr);
        if (n <= static_cast<ssize_t>(kEnvelopeBytes))
        {
            break;
        }
        if (std::memcmp(pkt.data(), kEnvelopeMagic.data(), kEnvelopeMagic.size()) != 0)
        {
            continue;
        }
        std::uint32_t senderTag = 0U;
        std::memcpy(&senderTag, pkt.data() + 4U, sizeof(senderTag));
        if (senderTag == m_instanceTag)
        {
            continue;
        }
        const auto rx = mesh_svc::VirtualLoraPipe::DecodeUdpDatagram(std::span<const std::uint8_t>{
            pkt.data() + kEnvelopeBytes, static_cast<std::size_t>(n) - kEnvelopeBytes});
        if (rx.has_value())
        {
            (void)pipe.Transmit(m_udpEndpoint, rx->rf, rx->DataSpan(), rx->rssiDbm,
                                rx->snrQuarterDb);
            ++m_loraUdpRxCount;
        }
    }
}

} // namespace gbx::simulator
