/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   SimulatorParityCheck.cpp
 *
 * Automated `--parity-check` suite exercising boot, 14 daemons, 18 app bindings,
 * `/flash` & `/sd`, Wi-Fi scan, OOBE persistence, Audio TX/RX PCM hooks, NMEA
 * GNSS fix, VirtualLoraPipe UDP datagram codec, loopback POSIX TCP bridge
 * handshake, and Recovery/Fastboot rendering & protocol command execution.
 */

#include "gbx/Simulator/HostOsRuntime.hpp"

#include <arpa/inet.h>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

#include "gbx/Environment/MeshRadioService/VirtualLoraPipe.hpp"

namespace gbx::simulator
{
namespace
{

using gbx::apps::desktop_shell::LiveWifiScanEntry;
using gbx::environment::mesh_radio_service::LoraRfParams;
using gbx::environment::mesh_radio_service::VirtualLoraPipe;

std::size_t CountNonBlackPixels(std::span<const std::uint16_t> px) noexcept
{
    std::size_t count = 0U;
    for (const std::uint16_t p : px)
    {
        if (p != 0U)
        {
            ++count;
        }
    }
    return count;
}

bool VerifyAudioHooks(HostOsRuntime& os) noexcept
{
    auto* svc = os.Services();
    auto* ra = os.RadioAudio();
    if (svc == nullptr || ra == nullptr || !os.AudioBridge().IsSinkAttached())
    {
        return false;
    }
    (void)svc->AudioOut().set_amplifier_muted(false, false);
    std::array<std::int16_t, 64U> tx{};
    for (std::size_t i = 0U; i < tx.size(); ++i)
    {
        tx[i] = static_cast<std::int16_t>((i & 1U) ? 8000 : -8000);
    }
    const auto w = svc->AudioOut().write_samples(tx);
    if (!w.has_value() || w.value() != tx.size() ||
        os.AudioBridge().TxSamplesForwarded() < tx.size())
    {
        return false;
    }
    std::array<std::int16_t, 32U> rxIn{};
    rxIn.fill(1234);
    if (!ra->AudioIn().PushRxDmaSamples(rxIn).is_ok())
    {
        return false;
    }
    std::array<std::int16_t, 32U> rxOut{};
    const auto r = ra->AudioIn().read_samples(rxOut);
    return r.has_value() && r.value() == rxIn.size() && rxOut[0U] == 1234;
}

bool VerifyGnssLora(HostOsRuntime& os) noexcept
{
    os.Tick(3000ULL);
    const auto h = os.QueryHealth();
    if (!h.gnssFixValid || os.RadioGnssBridge().GpsSentencesInjected() == 0U)
    {
        return false;
    }
    LoraRfParams rf{};
    const std::array<std::uint8_t, 5U> payload{{'H', 'E', 'L', 'L', 'O'}};
    std::array<std::uint8_t, VirtualLoraPipe::kMaxUdpDatagramBytes> dgram{};
    const auto enc = VirtualLoraPipe::EncodeUdpDatagram(rf, payload, -72, 28, false, dgram);
    if (!enc.has_value())
    {
        return false;
    }
    const auto dec = VirtualLoraPipe::DecodeUdpDatagram(
        std::span<const std::uint8_t>{dgram.data(), enc.value()});
    return dec.has_value() && dec->frameLen == payload.size() &&
           std::memcmp(dec->data.data(), payload.data(), payload.size()) == 0;
}

bool VerifyPosixBridgeLoopback(HostOsRuntime& os) noexcept
{
    auto* bridge = os.BridgeSync();
    if (bridge == nullptr || !os.BridgeTransport().IsAttached())
    {
        return false;
    }
    const int srvFd = ::socket(AF_INET, SOCK_STREAM, 0);
    if (srvFd < 0)
    {
        return false;
    }
    struct sockaddr_in sin
    {
    };
    sin.sin_family = AF_INET;
    sin.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sin.sin_port = 0U;
    socklen_t slen = sizeof(sin);
    if (::bind(srvFd, reinterpret_cast<const struct sockaddr*>(&sin), sizeof(sin)) != 0 ||
        ::listen(srvFd, 1) != 0 ||
        ::getsockname(srvFd, reinterpret_cast<struct sockaddr*>(&sin), &slen) != 0)
    {
        (void)::close(srvFd);
        return false;
    }
    const std::uint16_t port = ntohs(sin.sin_port);
    std::array<char, 32U> ep{};
    (void)std::snprintf(ep.data(), ep.size(), "127.0.0.1:%u", static_cast<unsigned>(port));
    (void)bridge->ConfigureEndpoint(ep.data(), {});
    bridge->UpdateWifiLink(true, -40, {127U, 0U, 0U, 1U}, {127U, 0U, 0U, 1U});
    (void)bridge->QueueAiPrompt(1U, 0U, "ping", 4000ULL);
    for (std::uint64_t t = 4000ULL; t <= 4200ULL; t += 20ULL)
    {
        bridge->Tick(t, 1790000000ULL, true);
        os.BridgeTransport().Poll(t, 1790000000ULL, true);
        if (os.BridgeTransport().ConnectSuccesses() > 0U &&
            bridge->Tcp().State() == api::networking::TcpState::Established)
        {
            break;
        }
        (void)::usleep(2000U);
    }
    const bool connected = (os.BridgeTransport().ConnectSuccesses() > 0U) &&
                           (bridge->Tcp().State() == api::networking::TcpState::Established);
    os.BridgeTransport().CloseSocket();
    (void)::close(srvFd);
    return connected;
}

bool VerifyBootModes(HostOsRuntime& os) noexcept
{
    os.EnterBootMode(HostBootMode::Recovery, 5000ULL);
    os.Render();
    const std::size_t recPx = CountNonBlackPixels(os.FramebufferPixels());
    if (recPx == 0U)
    {
        return false;
    }
    os.EnterBootMode(HostBootMode::Fastboot, 5100ULL);
    os.Render();
    const std::size_t fbPx = CountNonBlackPixels(os.FramebufferPixels());
    std::array<char, 128U> resp{};
    std::size_t respLen = 0U;
    const bool fbOk = os.BootRunner().InjectFastbootCommand("getvar:product", resp, respLen);
    os.EnterBootMode(HostBootMode::NormalOs, 5200ULL);
    return (fbPx > 0U) && fbOk && respLen >= 4U &&
           std::string_view{resp.data(), respLen}.find("OKAY") != std::string_view::npos;
}

} // namespace

int RunHostParityCheck(HostOsRuntime& os, const HostOsConfig& cfg) noexcept
{
    HostOsConfig testCfg = cfg;
    testCfg.loraUdpPort = 0U;
    testCfg.fastbootTcpPort = 0U;
    testCfg.initialMode = HostBootMode::NormalOs;
    if (!os.Boot(testCfg, 1000ULL))
    {
        (void)std::fprintf(stderr, "gbx_sim: parity boot FAILED\n");
        return 1;
    }
    const auto h1 = os.QueryHealth();
    if (!h1.booted || !h1.flashMounted || !h1.sdMounted || !h1.all18Bound ||
        h1.daemonsStarted != gbx::system_image::TDeckLiveServices::kDaemonCount)
    {
        (void)std::fprintf(stderr, "gbx_sim: parity health FAILED\n");
        return 1;
    }
    std::array<LiveWifiScanEntry, 8U> aps{};
    std::size_t apCount = 0U;
    auto& ctx = os.LiveContext();
    if (ctx.scanWifiNetworks == nullptr ||
        !ctx.scanWifiNetworks(ctx.hostCtx, aps.data(), aps.size(), apCount) || apCount == 0U)
    {
        (void)std::fprintf(stderr, "gbx_sim: parity Wi-Fi scan FAILED\n");
        return 1;
    }
    auto snap = os.Shell().BuildSettingsSnapshot();
    snap.oobeCompleted = true;
    (void)snap.theme.assign("daylight");
    os.Shell().ApplyPersistedSettings(snap);
    os.Shell().NotifySettingsChanged();
    os.SyncStorage();
    if (!os.RebootInPlace(2000ULL) || !os.QueryHealth().oobeCompleted)
    {
        (void)std::fprintf(stderr, "gbx_sim: parity reboot/OOBE FAILED\n");
        return 1;
    }
    os.Render();
    const std::size_t nonBlack = CountNonBlackPixels(os.FramebufferPixels());
    if (nonBlack == 0U)
    {
        (void)std::fprintf(stderr, "gbx_sim: parity framebuffer blank\n");
        return 1;
    }
    const bool audioOk = VerifyAudioHooks(os);
    const bool gnssLoraOk = VerifyGnssLora(os);
    const bool tcpOk = VerifyPosixBridgeLoopback(os);
    const bool bootOk = VerifyBootModes(os);
    if (!audioOk || !gnssLoraOk || !tcpOk || !bootOk)
    {
        (void)std::fprintf(
            stderr, "gbx_sim: parity subsystems FAILED (audio=%d gnssLora=%d tcp=%d boot=%d)\n",
            audioOk ? 1 : 0, gnssLoraOk ? 1 : 0, tcpOk ? 1 : 0, bootOk ? 1 : 0);
        return 1;
    }
    (void)std::printf(
        "gbx_sim parity OK (daemons=%zu, b18=%d, wifi=%zu, oobe=1, audio=1, gnss=1, lora=1, tcp=1, "
        "boot=1, px=%zu)\n",
        h1.daemonsStarted, h1.all18Bound ? 1 : 0, apCount, nonBlack);
    return 0;
}

} // namespace gbx::simulator
