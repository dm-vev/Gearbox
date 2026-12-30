/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   HostNetworkCallbacks.hpp
 *
 * Host Linux Wi-Fi scan (`nmcli` with deterministic fallback), virtual STA
 * link callback, and `/sys/class/power_supply` battery telemetry reader.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "gbx/Applications/DesktopShell/DesktopShellLiveContext.hpp"

namespace gbx::simulator
{

/// @brief Scans nearby Wi-Fi APs via `nmcli`, falling back to deterministic entries.
[[nodiscard]] bool HostScanWifiNetworks(apps::desktop_shell::LiveWifiScanEntry* outEntries,
                                        std::size_t maxEntries, std::size_t& outCount) noexcept;

/// @brief Parses a single `nmcli -t -f SSID,SIGNAL,CHAN,SECURITY` output line.
[[nodiscard]] bool ParseNmcliWifiLine(std::string_view line,
                                      apps::desktop_shell::LiveWifiScanEntry& out) noexcept;

/// @brief Reads laptop battery state from `/sys/class/power_supply/BAT{0,1}` or desktop defaults.
void ReadHostBatteryStatus(std::uint8_t& outPercent, bool& outCharging,
                           std::uint16_t& outMv) noexcept;

} // namespace gbx::simulator
