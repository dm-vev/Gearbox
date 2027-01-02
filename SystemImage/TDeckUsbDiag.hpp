/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckUsbDiag.hpp
 *
 * Non-blocking USB-Serial/JTAG diagnostic hooks (`GBXT`, `GBXO`, `GBXU`,
 * `GBXW`, `GBXR`, `GBXS`, `GBX1`, `GBX2`, `GBXQ`) and boot-time GT911 logs.
 */

#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <span>
#include <string_view>

#include "TDeckRuntimeAssembly.hpp"
#include "TDeckShellPersistence.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#if defined(__XTENSA__)
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersPeripherals.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersSocDma.hpp"
#include "gbx/Bootloader/Esp32S3/TouchGt911.hpp"
#endif

namespace gbx::system_image::detail
{

#if defined(__XTENSA__)
inline void LogTouchBootStatus(bootloader::esp32s3::HardwareBringup& hw,
                               const bootloader::esp32s3::TouchGt911& touch,
                               bootloader::esp32s3::InputTDeck& input) noexcept
{
    bootloader::TextBuffer<96> msg{};
    if (touch.IsDetected())
    {
        msg.Append("[OS] Touch GT911 ok addr=");
        msg.AppendHex(touch.Address7Bit(), false, true, 2);
        msg.Append(" id=");
        for (const auto ch : touch.ProductId())
        {
            if (ch >= 0x20U && ch <= 0x7EU)
            {
                const char c[2] = {static_cast<char>(ch), '\0'};
                msg.Append(c);
            }
        }
        hw.LogLine(msg.View());
        return;
    }
    msg.Append("[OS] Touch GT911 absent i2c=");
    bool any = false;
    for (bootloader::u8 addr = 0x08U; addr <= 0x77U; ++addr)
    {
        bootloader::u8 byte = 0U;
        bool nack = false;
        if (input.I2cWriteRead(addr, nullptr, 0U, &byte, 1U, &nack))
        {
            if (any)
            {
                msg.Append(",");
            }
            msg.AppendHex(addr, false, true, 2);
            any = true;
        }
    }
    if (!any)
    {
        msg.Append("none");
    }
    hw.LogLine(msg.View());
}

[[nodiscard]] inline bool IsUsbSerialHostActive(std::uint64_t nowMs) noexcept
{
    namespace r = bootloader::esp32s3::regs;
    static std::uint32_t s_lastSof = 0xFFFFFFFFU;
    static std::uint64_t s_lastSofMs = 0ULL;
    const std::uint32_t sof = r::ReadReg(r::kUsbSerialJtagFramNumReg) & 0x7FFU;
    if (sof != s_lastSof)
    {
        s_lastSof = sof;
        s_lastSofMs = nowMs;
    }
    return s_lastSofMs != 0ULL && (nowMs - s_lastSofMs) < 5000ULL;
}

inline void AppendIpv4(bootloader::TextBuffer<192>& buf,
                       const api::networking::Ipv4Address& ip) noexcept
{
    const auto oct = ip.octets();
    for (std::size_t i = 0U; i < 4U; ++i)
    {
        if (i > 0U)
            buf.Append(".");
        buf.AppendUint(oct[i]);
    }
}

inline void LogNetDiagStatus(bootloader::esp32s3::HardwareBringup& hw,
                             TDeckRuntimeAssembly& assembly,
                             const apps::desktop_shell::DesktopShellLiveContext& liveCtx) noexcept
{
    auto* wl = assembly.WifiLink();
    auto* br = assembly.BridgeSync();
    auto* radio = (wl != nullptr) ? &wl->Radio() : nullptr;
    bootloader::TextBuffer<192> ln{"[DIAG] wifi="};
    ln.AppendUint((br != nullptr && br->IsWifiConnected()) ? 1U : 0U);
    ln.Append(" sta=");
    ln.AppendUint(radio ? static_cast<bootloader::u32>(radio->StaState()) : 0U);
    ln.Append(" ph=");
    ln.AppendUint(wl ? static_cast<bootloader::u32>(wl->Phase()) : 0U);
    ln.Append(" ip=");
    if (br != nullptr)
        AppendIpv4(ln, br->Netif().Config().localIp);
    ln.Append(" gw=");
    if (br != nullptr)
        AppendIpv4(ln, br->Netif().Config().gateway);
    ln.Append(" br=");
    ln.AppendUint((br != nullptr && br->IsBridgeConnected()) ? 1U : 0U);
    ln.Append(" ack=");
    ln.AppendUint((br != nullptr && br->IsHelloAcked()) ? 1U : 0U);
    ln.Append(" tg=");
    ln.AppendUint(static_cast<bootloader::u32>(liveCtx.telegramAuth.state));
    ln.Append(" qr=");
    ln.AppendUint(static_cast<bootloader::u32>(liveCtx.telegramAuth.qrUrl.size()));
    ln.Append(" tx=");
    ln.AppendUint(wl ? wl->TxFramesSent() : 0U);
    ln.Append(" rx=");
    ln.AppendUint(wl ? wl->RxFramesProcessed() : 0U);
    ln.Append(" rrx=");
    ln.AppendUint(radio ? radio->RxFrames() : 0U);
    ln.Append(" tcp=");
    ln.AppendUint(wl ? wl->TcpSegmentsForwarded() : 0U);
    hw.LogLine(ln.View());
}

inline void ScrubDiagLine(std::array<char, 160U>& buf, std::size_t& len) noexcept
{
    volatile char* p = buf.data();
    for (std::size_t i = 0U; i < buf.size(); ++i)
    {
        p[i] = '\0';
    }
    len = 0U;
    std::atomic_signal_fence(std::memory_order_seq_cst);
}

inline void RunWifiDiagScan(bootloader::esp32s3::HardwareBringup& hw,
                            apps::desktop_shell::DesktopShellLiveContext& liveCtx) noexcept
{
    if (liveCtx.scanWifiNetworks == nullptr)
    {
        hw.LogLine("[DIAG] WiFi scan hook null");
        return;
    }
    std::array<apps::desktop_shell::LiveWifiScanEntry, 8U> aps{};
    std::size_t found = 0U;
    const bool ok = liveCtx.scanWifiNetworks(liveCtx.hostCtx, aps.data(), aps.size(), found);
    bootloader::TextBuffer<96> hdr{ok ? "[DIAG] WiFi ok n=" : "[DIAG] WiFi FAIL n="};
    hdr.AppendUint(static_cast<bootloader::u32>(found));
    hw.LogLine(hdr.View());
    const std::size_t show = (found < 5U) ? found : 5U;
    for (std::size_t i = 0U; i < show; ++i)
    {
        bootloader::TextBuffer<96> line{"[DIAG] AP: "};
        line.Append(aps[i].ssid.view());
        line.Append(" rssi=");
        if (aps[i].rssiDbm < 0)
        {
            line.Append("-");
            line.AppendUint(static_cast<bootloader::u32>(-aps[i].rssiDbm));
        }
        else
        {
            line.AppendUint(static_cast<bootloader::u32>(aps[i].rssiDbm));
        }
        hw.LogLine(line.View());
    }
}

inline void ApplyDiagLineCmd(char mode, std::string_view line,
                             bootloader::esp32s3::HardwareBringup& hw, TDeckStorageClock& sc,
                             apps::desktop_shell::DesktopShellLiveContext& liveCtx,
                             apps::desktop_shell::DesktopShell& shell) noexcept
{
    const std::size_t sep = line.find('\t');
    if (sep == std::string_view::npos)
    {
        hw.LogLine("[DIAG] cfg bad format");
        return;
    }
    const std::string_view a = line.substr(0U, sep);
    const std::string_view b = line.substr(sep + 1U);
    auto& ob = shell.MutableSetup();
    if (mode == '1')
    {
        (void)ob.m_wifiSsid.assign(a);
        (void)ob.m_wifiPassword.assign(b);
        liveCtx.settingsSaved =
            SavePersistedSettingsSnapshot(sc, liveCtx, shell.BuildSettingsSnapshot());
        const bool ok =
            (liveCtx.connectWifi != nullptr) &&
            liveCtx.connectWifi(liveCtx.hostCtx, ob.m_wifiSsid.view(), ob.m_wifiPassword.view());
        hw.LogLine(ok ? "[DIAG] WiFi cfg ok" : "[DIAG] WiFi cfg fail");
        return;
    }
    (void)ob.m_bridgeHost.assign(a.empty() ? apps::desktop_shell::kDefaultBridgeHost : a);
    (void)ob.m_bridgeToken.assign(b);
    liveCtx.settingsSaved =
        SavePersistedSettingsSnapshot(sc, liveCtx, shell.BuildSettingsSnapshot());
    const bool ok =
        (liveCtx.configureBridge != nullptr) &&
        liveCtx.configureBridge(liveCtx.hostCtx, ob.m_bridgeHost.view(), ob.m_bridgeToken.view());
    bootloader::TextBuffer<64> msg{ok ? "[DIAG] Bridge cfg ok len="
                                      : "[DIAG] Bridge cfg fail len="};
    msg.AppendUint(static_cast<bootloader::u32>(ob.m_bridgeToken.size()));
    hw.LogLine(msg.View());
}

inline void LogTouchFlashDiag(bootloader::esp32s3::HardwareBringup& hw,
                              const bootloader::esp32s3::TouchGt911& touch,
                              bootloader::esp32s3::InputTDeck& input, TDeckStorageClock& sc,
                              const apps::desktop_shell::DesktopShell& shell) noexcept
{
    LogTouchBootStatus(hw, touch, input);
    const auto tel = sc.FlashFs().Telemetry();
    bootloader::TextBuffer<96> st{"[DIAG] flash="};
    st.AppendUint(sc.IsFlashMounted() ? 1U : 0U);
    st.Append(" settings=");
    st.AppendUint(sc.Storage().FlashFileExists("config/settings.gbx") ? 1U : 0U);
    st.Append(" oobe=");
    st.AppendUint(shell.Security().m_oobe.m_completed ? 1U : 0U);
    st.Append(" ent=");
    st.AppendUint(static_cast<bootloader::u32>(sc.FlashFs().UsedEntryCount()));
    st.Append("/");
    st.AppendUint(
        static_cast<bootloader::u32>(kernel::virtual_file_system::LittleFsVolume::kMaxEntries));
    st.Append(" free=");
    st.AppendUint(tel.freeDataBlocks);
    hw.LogLine(st.View());
}

inline void PollUsbDiagCommand(bootloader::esp32s3::HardwareBringup& hw,
                               const bootloader::esp32s3::TouchGt911& touch,
                               bootloader::esp32s3::InputTDeck& input, TDeckStorageClock& sc,
                               TDeckRuntimeAssembly& assembly,
                               apps::desktop_shell::DesktopShellLiveContext& liveCtx,
                               apps::desktop_shell::DesktopShell& shell) noexcept
{
    namespace r = bootloader::esp32s3::regs;
    static std::uint8_t s_match = 0U;
    static char s_lineMode = '\0';
    static std::array<char, 160U> s_lineBuf{};
    static std::size_t s_lineLen = 0U;
    constexpr char kPrefix[3] = {'G', 'B', 'X'};
    const int budget = (s_lineMode != '\0') ? 128 : 16;
    for (int iter = 0; iter < budget; ++iter)
    {
        if ((r::ReadReg(r::kUsbSerialJtagEp1ConfReg) & r::kUsbSerialJtagOutEpDataAvail) == 0U)
        {
            return;
        }
        const char ch = static_cast<char>(r::ReadReg(r::kUsbSerialJtagEp1Reg) & 0xFFU);
        if (s_lineMode != '\0')
        {
            if (ch == '\r' || ch == '\n')
            {
                const char mode = s_lineMode;
                s_lineMode = '\0';
                ApplyDiagLineCmd(mode, {s_lineBuf.data(), s_lineLen}, hw, sc, liveCtx, shell);
                ScrubDiagLine(s_lineBuf, s_lineLen);
            }
            else if (s_lineLen < s_lineBuf.size())
            {
                s_lineBuf[s_lineLen++] = ch;
            }
            continue;
        }
        if (s_match < 3U)
        {
            s_match = (ch == kPrefix[s_match]) ? static_cast<std::uint8_t>(s_match + 1U)
                                               : ((ch == 'G') ? 1U : 0U);
            continue;
        }
        s_match = 0U;
        if (ch == '1' || ch == '2')
        {
            ScrubDiagLine(s_lineBuf, s_lineLen);
            s_lineMode = ch;
        }
        else if (ch == 'T')
        {
            LogTouchFlashDiag(hw, touch, input, sc, shell);
        }
        else if (ch == 'O' || ch == 'U')
        {
            auto snap = shell.BuildSettingsSnapshot();
            snap.oobeCompleted = (ch == 'O');
            liveCtx.settingsSaved = SavePersistedSettingsSnapshot(sc, liveCtx, snap);
        }
        else if (ch == 'W')
        {
            RunWifiDiagScan(hw, liveCtx);
        }
        else if (ch == 'S')
        {
            LogNetDiagStatus(hw, assembly, liveCtx);
        }
        else if (ch == 'Q')
        {
            const bool ok = (liveCtx.telegramAuthAction != nullptr) &&
                            liveCtx.telegramAuthAction(liveCtx.hostCtx, 1U, {});
            bootloader::TextBuffer<64> qm{ok ? "[DIAG] TG qr sent state="
                                             : "[DIAG] TG qr fail state="};
            qm.AppendUint(static_cast<bootloader::u32>(liveCtx.telegramAuth.state));
            qm.Append(" qrlen=");
            qm.AppendUint(static_cast<bootloader::u32>(liveCtx.telegramAuth.qrUrl.size()));
            hw.LogLine(qm.View());
        }
        else if (ch == 'R')
        {
            hw.LogLine("[DIAG] Rebooting...");
            hw.Reboot();
        }
    }
}
#endif

} // namespace gbx::system_image::detail
