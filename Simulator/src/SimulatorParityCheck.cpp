/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   SimulatorParityCheck.cpp
 *
 * Automated `--parity-check` suite exercising boot, 14 daemons, 18 app bindings,
 * `/flash`, `/sd` importer, `boot_meta.bin` persistence, Wi-Fi scan, OOBE,
 * Audio TX/RX, NMEA GNSS fix, VirtualLoraPipe UDP datagrams, loopback POSIX
 * TCP bridge handshake, and Recovery/Fastboot rendering & commands.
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

#include "gbx/Applications/AiAssistant/AiLiveBinding.hpp"
#include "gbx/Applications/MailClient/MailLiveBinding.hpp"
#include "gbx/Applications/MeshCommunicator/MeshLiveBinding.hpp"
#include "gbx/Applications/RssReader/RssLiveBinding.hpp"
#include "gbx/Applications/TelegramCommunicator/TelegramLiveBinding.hpp"
#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Environment/MeshRadioService/VirtualLoraPipe.hpp"
#include "gbx/Simulator/HostSdImporter.hpp"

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
        count += (p != 0U) ? 1U : 0U;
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
    const auto before = os.AudioBridge().TxSamplesForwarded();
    const auto w = svc->AudioOut().write_samples(tx);
    if (!w.has_value() || w.value() != tx.size() ||
        os.AudioBridge().TxSamplesForwarded() - before != tx.size())
    {
        return false;
    }
    std::array<std::int16_t, 32U> rxIn{};
    rxIn.fill(1234);
    auto& input = ra->AudioIn();
    if (!ra->Stats().audioRxInitialized || !input.initialize().is_ok())
        return false;
    std::array<std::int16_t, 32U> rxOut{};
    const bool pushed = input.PushRxDmaSamples(rxIn).is_ok();
    const auto r = input.read_samples(rxOut);
    return input.Shutdown().is_ok() && pushed && r && *r == rxIn.size() && rxOut == rxIn;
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
    socklen_t slen = sizeof(sin);
    if (::bind(srvFd, reinterpret_cast<const struct sockaddr*>(&sin), sizeof(sin)) != 0 ||
        ::listen(srvFd, 1) != 0 ||
        ::getsockname(srvFd, reinterpret_cast<struct sockaddr*>(&sin), &slen) != 0)
    {
        (void)::close(srvFd);
        return false;
    }
    std::array<char, 32U> ep{};
    (void)std::snprintf(ep.data(), ep.size(), "127.0.0.1:%u",
                        static_cast<unsigned>(ntohs(sin.sin_port)));
    (void)bridge->ConfigureEndpoint(ep.data(), "loopback-parity");
    bridge->UpdateWifiLink(true, -40, {127U, 0U, 0U, 1U}, {127U, 0U, 0U, 1U});
    (void)bridge->QueueAiPrompt(1U, 0U, "ping", 4700ULL);
    for (std::uint64_t t = 4700ULL; t <= 4900ULL; t += 20ULL)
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

bool VerifyBootMetaSdImport(HostOsRuntime& os, std::string_view stateDir) noexcept
{
    bootloader::BootMetadataStore store{os.BootFlash()};
    bootloader::BootOtaMetadata ota = bootloader::BootMetadataStore::DefaultOta();
    ota.active_slot = bootloader::BootSlotId::SlotB;
    if (!store.CommitOta(ota).is_ok())
    {
        return false;
    }
    std::array<char, 288U> importDir{};
    std::array<char, 320U> filePath{};
    const int n1 = std::snprintf(importDir.data(), importDir.size(), "%.*s/sd_imp_test",
                                 static_cast<int>(stateDir.size()), stateDir.data());
    if (n1 <= 0 || !EnsureHostDirectory(importDir.data()).is_ok())
    {
        return false;
    }
    (void)std::snprintf(filePath.data(), filePath.size(), "%s/hello.txt", importDir.data());
    FILE* f = std::fopen(filePath.data(), "wb");
    if (f == nullptr)
    {
        return false;
    }
    (void)std::fwrite("GBX6", 1U, 4U, f);
    (void)std::fclose(f);
    const auto caller = system_image::VfsStorageFileAdapter::SystemCaller();
    const bool rmBefore = os.StorageClock().Vfs().Unlink("/sd/hello.txt", caller).is_ok();
    (void)rmBefore;
    const std::size_t imported = ImportHostDirectoryToSd(importDir.data(), os.StorageClock());
    const auto statRes = os.StorageClock().Vfs().Stat("/sd/hello.txt", caller);
    (void)std::remove(filePath.data());
    return imported == 1U && statRes.has_value() && statRes->sizeBytes == 4U;
}

bool VerifyMeshInbound(HostOsRuntime& os) noexcept
{
    auto* svc = os.Services();
    auto* radio = os.RadioAudio();
    auto* meshBind = os.LiveContext().mesh;
    if (!svc || !radio || !meshBind)
        return false;
    auto& daemon = svc->Mesh();
    auto& pipe = radio->LoraPipe();
    const auto rf = daemon.CurrentRfParams();
    const auto peer = pipe.RegisterEndpoint(rf);
    constexpr std::uint32_t sender = 0x22222222U;
    const auto prevVer = os.LiveContext().bridgeStatus.commsVersion;
    std::array<std::uint8_t, 64U> wire{};
    const auto enc = api::mesh_radio::MeshCoreCodec::EncodeDirectWire(
        sender, daemon.LocalNodeNumber(), 99U, "hi-lora", false, false, wire);
    if (!peer || !enc || !pipe.Transmit(*peer, rf, {wire.data(), *enc}, -65, 24).is_ok() ||
        !daemon.Pump(4500ULL).is_ok())
        return false;
    os.Tick(4600ULL);
    const auto& ctrl = meshBind->Controller();
    for (std::size_t i = 0; i < ctrl.ThreadCount(); ++i)
    {
        const auto* thread = ctrl.ThreadAt(i);
        if (thread && thread->peerNode32 == sender && thread->lastPreview.view() == "hi-lora")
            return os.LiveContext().bridgeStatus.commsVersion != prevVer;
    }
    return false;
}

bool VerifyBootModes(HostOsRuntime& os) noexcept
{
    os.EnterBootMode(HostBootMode::Recovery, 5000ULL);
    os.Render();
    const std::size_t recPx = CountNonBlackPixels(os.FramebufferPixels());
    bootloader::BootOtaMetadata loaded{};
    bootloader::BootMetadataStore store{os.BootFlash()};
    const bool metaPersisted =
        store.LoadOta(loaded) && loaded.active_slot == bootloader::BootSlotId::SlotB;
    os.EnterBootMode(HostBootMode::Fastboot, 5100ULL);
    os.Render();
    const std::size_t fbPx = CountNonBlackPixels(os.FramebufferPixels());
    std::array<char, 128U> resp{};
    std::size_t respLen = 0U;
    const bool fbOk = os.BootRunner().InjectFastbootCommand("getvar:product", resp, respLen);
    os.EnterBootMode(HostBootMode::NormalOs, 5200ULL);
    return (recPx > 0U) && (fbPx > 0U) && metaPersisted && fbOk && respLen >= 4U &&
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
    const bool sdMetaOk = VerifyBootMetaSdImport(os, testCfg.stateDir);
    auto snap = os.Shell().BuildSettingsSnapshot();
    if (!snap.pins.configured && !snap.pins.Enroll("2468", "97531"))
    {
        (void)std::fprintf(stderr, "gbx_sim: parity PIN enrollment FAILED\n");
        return 1;
    }
    snap.oobeCompleted = true;
    (void)snap.theme.assign("daylight");
    os.Shell().ApplyPersistedSettings(snap);
    os.Shell().NotifySettingsChanged();
    os.SyncStorage();
    if (!ctx.settingsSaved || !os.RebootInPlace(2000ULL) || !os.QueryHealth().oobeCompleted)
    {
        (void)std::fprintf(stderr, "gbx_sim: parity reboot/OOBE FAILED\n");
        return 1;
    }
    os.Render();
    const std::size_t nonBlack = CountNonBlackPixels(os.FramebufferPixels());
    const bool audioOk = VerifyAudioHooks(os);
    const bool gnssLoraOk = VerifyGnssLora(os);
    const bool meshRxOk = VerifyMeshInbound(os);
    const bool tcpOk = VerifyPosixBridgeLoopback(os);
    const bool bootOk = VerifyBootModes(os);
    if (nonBlack == 0U || !sdMetaOk || !audioOk || !gnssLoraOk || !meshRxOk || !tcpOk || !bootOk)
    {
        (void)std::fprintf(
            stderr,
            "gbx_sim: parity FAILED (px=%zu sdMeta=%d audio=%d gnss=%d meshRx=%d tcp=%d boot=%d)\n",
            nonBlack, sdMetaOk ? 1 : 0, audioOk ? 1 : 0, gnssLoraOk ? 1 : 0, meshRxOk ? 1 : 0,
            tcpOk ? 1 : 0, bootOk ? 1 : 0);
        return 1;
    }
    (void)std::printf(
        "gbx_sim parity OK (daemons=%zu, b18=1, wifi=%zu, oobe=1, sdMeta=1, audio=1, gnss=1, "
        "meshRx=1, tcp=1, boot=1, px=%zu)\n",
        h1.daemonsStarted, apCount, nonBlack);
    return 0;
}

int RunHeadlessBridgeSync(HostOsRuntime& os) noexcept
{
    auto* bridge = os.BridgeSync();
    std::uint64_t ackTime = 0ULL;
    for (std::uint64_t t = 1020ULL; t <= 4000ULL; t += 20ULL)
    {
        os.Tick(t);
        if (bridge != nullptr && bridge->IsBridgeConnected() && bridge->IsHelloAcked())
        {
            if (ackTime == 0ULL)
            {
                ackTime = t;
            }
            if (t >= (ackTime + 300ULL))
            {
                break;
            }
        }
        (void)::usleep(10000U);
    }
    const bool conn = (bridge != nullptr) && bridge->IsBridgeConnected();
    const bool ack = (bridge != nullptr) && bridge->IsHelloAcked();
    const auto ver = os.LiveContext().bridgeStatus.commsVersion;
    (void)std::printf("gbx_sim: bridge sync (connected=%d helloAck=%d commsVer=%u)\n", conn ? 1 : 0,
                      ack ? 1 : 0, static_cast<unsigned>(ver));
    return (conn && ack) ? 0 : 1;
}

} // namespace gbx::simulator
