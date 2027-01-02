/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellIndicators.hpp
 */
#pragma once

#include "gbx/Applications/DesktopShell/DesktopShellLiveContext.hpp"

namespace gbx::apps::desktop_shell
{
// Values affecting standby rows or background tasks even when the total does not change.
struct LiveIndicators
{
    std::uint16_t mail{};
    std::uint16_t telegram{};
    std::uint16_t mesh{};
    bool mailAvailable{};
    bool telegramAvailable{};
    bool meshAvailable{};
    bool bridgeOnline{};
    bool mediaActive{};
    bool meshReceiving{};
    bool meshFresh{};
    [[nodiscard]] bool operator==(const LiveIndicators&) const noexcept = default;
};

struct LiveAgenda
{
    const pocket_pim::IPimStoragePort* source{};
    std::uint32_t day{};
    std::uint16_t minute{};
    bool available{};
    foundation::StaticString<64U> next{};
};
} // namespace gbx::apps::desktop_shell
