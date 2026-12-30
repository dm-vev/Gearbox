/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostNetworkCallbacks.cpp
 *
 * Zero-heap-STL host Wi-Fi scanner (`nmcli`), fallback AP catalog, and
 * Linux sysfs battery reader for full-parity desktop simulation.
 */

#include "gbx/Simulator/HostNetworkCallbacks.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <span>
#include <string_view>

namespace gbx::simulator
{
namespace
{

[[nodiscard]] bool ParseUnsigned(std::string_view text, std::uint32_t& out) noexcept
{
    if (text.empty())
    {
        return false;
    }
    std::uint32_t val = 0U;
    for (const char ch : text)
    {
        if (ch == ' ' || ch == '\r' || ch == '\n')
        {
            break;
        }
        if (ch < '0' || ch > '9')
        {
            return false;
        }
        val = (val * 10U) + static_cast<std::uint32_t>(ch - '0');
    }
    out = val;
    return true;
}

[[nodiscard]] std::size_t FindUnescapedColon(std::string_view text, std::size_t from) noexcept
{
    for (std::size_t i = from; i < text.size(); ++i)
    {
        if (text[i] == ':' && (i == 0U || text[i - 1U] != '\\'))
        {
            return i;
        }
    }
    return std::string_view::npos;
}

[[nodiscard]] bool ReadSmallTextFile(const char* path, std::span<char> outBuf,
                                     std::size_t& outLen) noexcept
{
    outLen = 0U;
    FILE* f = std::fopen(path, "r");
    if (f == nullptr)
    {
        return false;
    }
    const std::size_t n = std::fread(outBuf.data(), 1U, outBuf.size() - 1U, f);
    (void)std::fclose(f);
    outBuf[n] = '\0';
    outLen = n;
    return n > 0U;
}

void AppendFallbackAps(apps::desktop_shell::LiveWifiScanEntry* outEntries, std::size_t maxEntries,
                       std::size_t& outCount) noexcept
{
    struct FallbackAp
    {
        std::string_view ssid;
        std::int8_t rssi;
        std::uint8_t chan;
        std::uint8_t auth;
    };
    static constexpr std::array<FallbackAp, 3U> kDefaults{{
        {"HostNetwork", -42, 6U, 3U},
        {"GearboxLab-2.4G", -58, 1U, 3U},
        {"CafeMesh", -71, 11U, 0U},
    }};
    for (const auto& ap : kDefaults)
    {
        if (outCount >= maxEntries)
        {
            break;
        }
        auto& dst = outEntries[outCount++];
        dst.ssid.clear();
        (void)dst.ssid.assign(ap.ssid);
        dst.rssiDbm = ap.rssi;
        dst.channel = ap.chan;
        dst.authMode = ap.auth;
    }
}

} // namespace

bool ParseNmcliWifiLine(std::string_view line, apps::desktop_shell::LiveWifiScanEntry& out) noexcept
{
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
    {
        line.remove_suffix(1U);
    }
    const std::size_t c1 = FindUnescapedColon(line, 0U);
    if (c1 == std::string_view::npos || c1 == 0U)
    {
        return false;
    }
    const std::size_t c2 = FindUnescapedColon(line, c1 + 1U);
    if (c2 == std::string_view::npos)
    {
        return false;
    }
    const std::size_t c3 = FindUnescapedColon(line, c2 + 1U);
    const std::string_view rawSsid = line.substr(0U, c1);
    const std::string_view sigText = line.substr(c1 + 1U, c2 - (c1 + 1U));
    const std::string_view chanText = (c3 == std::string_view::npos)
                                          ? line.substr(c2 + 1U)
                                          : line.substr(c2 + 1U, c3 - (c2 + 1U));
    const std::string_view secText =
        (c3 == std::string_view::npos) ? std::string_view{} : line.substr(c3 + 1U);

    std::uint32_t sig = 0U;
    std::uint32_t chan = 0U;
    if (!ParseUnsigned(sigText, sig))
    {
        return false;
    }
    (void)ParseUnsigned(chanText, chan);
    if (sig > 100U)
    {
        sig = 100U;
    }

    out.ssid.clear();
    for (std::size_t i = 0U; i < rawSsid.size() && out.ssid.size() < 32U; ++i)
    {
        if (rawSsid[i] == '\\' && (i + 1U) < rawSsid.size())
        {
            ++i;
        }
        (void)out.ssid.append(std::string_view{&rawSsid[i], 1U});
    }
    if (out.ssid.empty())
    {
        return false;
    }
    out.rssiDbm = static_cast<std::int8_t>(-100 + static_cast<int>(sig / 2U));
    out.channel = static_cast<std::uint8_t>(chan > 255U ? 0U : chan);
    out.authMode = (secText.empty() || secText == "--") ? 0U : 3U;
    return true;
}

bool HostScanWifiNetworks(apps::desktop_shell::LiveWifiScanEntry* outEntries,
                          std::size_t maxEntries, std::size_t& outCount) noexcept
{
    outCount = 0U;
    if (outEntries == nullptr || maxEntries == 0U)
    {
        return false;
    }
    FILE* pipe = ::popen("nmcli -t -f SSID,SIGNAL,CHAN,SECURITY dev wifi list 2>/dev/null", "r");
    if (pipe != nullptr)
    {
        std::array<char, 256U> lineBuf{};
        while (outCount < maxEntries &&
               std::fgets(lineBuf.data(), static_cast<int>(lineBuf.size()), pipe) != nullptr)
        {
            apps::desktop_shell::LiveWifiScanEntry candidate{};
            if (!ParseNmcliWifiLine(std::string_view{lineBuf.data()}, candidate))
            {
                continue;
            }
            bool duplicate = false;
            for (std::size_t i = 0U; i < outCount; ++i)
            {
                if (outEntries[i].ssid.view() == candidate.ssid.view())
                {
                    if (candidate.rssiDbm > outEntries[i].rssiDbm)
                    {
                        outEntries[i] = candidate;
                    }
                    duplicate = true;
                    break;
                }
            }
            if (!duplicate)
            {
                outEntries[outCount++] = candidate;
            }
        }
        (void)::pclose(pipe);
    }
    if (outCount == 0U)
    {
        AppendFallbackAps(outEntries, maxEntries, outCount);
    }
    return true;
}

void ReadHostBatteryStatus(std::uint8_t& outPercent, bool& outCharging,
                           std::uint16_t& outMv) noexcept
{
    static constexpr std::array<const char*, 2U> kCapPaths{{
        "/sys/class/power_supply/BAT0/capacity",
        "/sys/class/power_supply/BAT1/capacity",
    }};
    static constexpr std::array<const char*, 2U> kStatPaths{{
        "/sys/class/power_supply/BAT0/status",
        "/sys/class/power_supply/BAT1/status",
    }};
    std::array<char, 32U> buf{};
    std::size_t n = 0U;
    for (std::size_t i = 0U; i < kCapPaths.size(); ++i)
    {
        if (!ReadSmallTextFile(kCapPaths[i], buf, n))
        {
            continue;
        }
        std::uint32_t pct = 0U;
        if (ParseUnsigned(std::string_view{buf.data(), n}, pct))
        {
            outPercent = static_cast<std::uint8_t>(pct > 100U ? 100U : pct);
            outCharging = false;
            if (ReadSmallTextFile(kStatPaths[i], buf, n))
            {
                const std::string_view st{buf.data(), n};
                outCharging = (st.find("Charging") != std::string_view::npos) ||
                              (st.find("Full") != std::string_view::npos);
            }
            outMv =
                static_cast<std::uint16_t>(3300U + (static_cast<std::uint32_t>(outPercent) * 9U));
            return;
        }
    }
    outPercent = 88U;
    outCharging = true;
    outMv = 4080U;
}

} // namespace gbx::simulator
