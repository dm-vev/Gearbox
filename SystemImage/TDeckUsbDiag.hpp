/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckUsbDiag.hpp
 *
 * Non-blocking USB-Serial/JTAG diagnostic hooks (`GBXT`, `GBXO`, `GBXU`,
 * `GBXW`, `GBXR`) and boot-time I2C0 / GT911 diagnostics for real-silicon QA.
 */

#pragma once

#include <array>
#include <cstdint>
#include <span>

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
        const bool ok = input.I2cWriteRead(addr, nullptr, 0U, &byte, 1U, &nack);
        if (ok)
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

inline void PollUsbDiagCommand(bootloader::esp32s3::HardwareBringup& hw,
                               const bootloader::esp32s3::TouchGt911& touch,
                               bootloader::esp32s3::InputTDeck& input, TDeckStorageClock& sc,
                               apps::desktop_shell::DesktopShellLiveContext& liveCtx,
                               apps::desktop_shell::DesktopShell& shell) noexcept
{
    namespace r = bootloader::esp32s3::regs;
    static std::uint8_t s_match = 0U;
    constexpr char kPrefix[3] = {'G', 'B', 'X'};
    for (int iter = 0; iter < 8; ++iter)
    {
        if ((r::ReadReg(r::kUsbSerialJtagEp1ConfReg) & r::kUsbSerialJtagOutEpDataAvail) == 0U)
        {
            return;
        }
        const char ch = static_cast<char>(r::ReadReg(r::kUsbSerialJtagEp1Reg) & 0xFFU);
        if (s_match < 3U)
        {
            s_match = (ch == kPrefix[s_match]) ? static_cast<std::uint8_t>(s_match + 1U)
                                               : ((ch == 'G') ? 1U : 0U);
            continue;
        }
        s_match = 0U;
        if (ch == 'T')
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
            st.AppendUint(static_cast<bootloader::u32>(
                kernel::virtual_file_system::LittleFsVolume::kMaxEntries));
            st.Append(" free=");
            st.AppendUint(tel.freeDataBlocks);
            hw.LogLine(st.View());
        }
        else if (ch == 'O' || ch == 'U')
        {
            auto snap = shell.BuildSettingsSnapshot();
            snap.oobeCompleted = (ch == 'O');
            SavePersistedSettingsSnapshot(sc, &liveCtx, snap);
        }
        else if (ch == 'W')
        {
            RunWifiDiagScan(hw, liveCtx);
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
