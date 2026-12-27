/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: Launcher
 * File:   LauncherLiveBinding.hpp
 *
 * Live `/sd/apps/` package scan, unread-badge synchronization, and
 * `/sd/sys/launcher.ckpt` state persistence for `LauncherModel`.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Zero static mutable `.bss`/`.data`.
 *   - Falls back gracefully to the built-in catalog when `/sd/apps/` is empty.
 *
 * Concurrency:
 *   - Single-threaded app-loop ownership.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/Launcher/LauncherModel.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::launcher
{

/// @brief Compact descriptor for a discovered `.gbx` package under `/sd/apps/`.
struct InstalledAppInfo
{
    foundation::StaticString<32U> appId{};
    std::uint16_t unreadCount{0U};
};

/// @brief Portable registry + SD state port for Launcher.
class ILauncherLivePort
{
public:
    virtual ~ILauncherLivePort() noexcept = default;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ScanInstalledPackages(std::span<InstalledAppInfo> outApps) noexcept = 0;

    [[nodiscard]] virtual foundation::Status
    WriteState(std::string_view path, std::span<const std::uint8_t> data) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ReadState(std::string_view path, std::span<std::uint8_t> outData) noexcept = 0;
};

/// @brief Connects `LauncherModel` to live package discovery, unread badges, and SD state.
class LauncherLiveBinding
{
public:
    static constexpr std::string_view kStatePath = "/sd/sys/launcher.ckpt";

    LauncherLiveBinding(LauncherModel& model, ILauncherLivePort& port) noexcept
        : m_model(model)
        , m_port(port)
    {
    }

    /// @brief Refreshes unread badges from all live installed packages returned by the port.
    [[nodiscard]] foundation::Expected<std::size_t> SyncPackages() noexcept
    {
        std::array<InstalledAppInfo, LauncherModel::kCatalogSize> apps{};
        auto count = m_port.ScanInstalledPackages(apps);
        if (!count.has_value())
        {
            return count;
        }
        std::size_t matched = 0U;
        const std::size_t appCount = std::min(count.value(), apps.size());
        for (std::size_t i = 0U; i < appCount; ++i)
        {
            if (m_model.SetUnreadCount(apps[i].appId.view(), apps[i].unreadCount).is_ok())
            {
                ++matched;
            }
        }
        return matched;
    }

    [[nodiscard]] foundation::Status SaveState(std::span<std::uint8_t> envScratch) noexcept
    {
        const auto n = m_model.SaveCheckpoint(envScratch);
        if (!n.has_value())
        {
            return n.error();
        }
        return m_port.WriteState(kStatePath,
                                 envScratch.subspan(0U, std::min(n.value(), envScratch.size())));
    }

    [[nodiscard]] foundation::Status LoadState(std::span<std::uint8_t> envScratch) noexcept
    {
        const auto n = m_port.ReadState(kStatePath, envScratch);
        if (!n.has_value())
        {
            return n.error();
        }
        return m_model.RestoreCheckpoint(
            envScratch.subspan(0U, std::min(n.value(), envScratch.size())));
    }

private:
    LauncherModel& m_model;
    ILauncherLivePort& m_port;
};

} // namespace gbx::apps::launcher
