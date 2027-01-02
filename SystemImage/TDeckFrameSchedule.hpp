/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer: System Image — T-Deck Plus
 * Module: gbx_tdeck_os
 * File: TDeckFrameSchedule.hpp
 */
#pragma once
#if defined(__XTENSA__)
#include "TDeckOsServices.hpp"
#endif
#include "TDeckDisplayPump.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

namespace gbx::system_image::detail
{
class FrameSchedule
{
public:
    using Shell = apps::desktop_shell::DesktopShell;
    DisplayPump display{};
    std::uint64_t lastFrame{};

    template <typename Bus, typename Driver>
    bool Present(Shell& shell, std::uint64_t now, bool input, Bus& bus, std::uint8_t slot,
                 Driver& driver, std::span<std::uint16_t> pixels) noexcept
    {
        if (!display.Pending() && TickDue(now, input, shell))
        {
            shell.Tick(now);
        }
        if (!display.Pending() && shell.NeedsRender(now) && PaintDue(now, input, shell))
        {
            shell.Render(pixels);
#if defined(__XTENSA__)
            if (auto* os = TDeckOsServices::Active())
                os->CompositeOverlay(pixels, now);
#endif
            display = DisplayPump(shell.LastRenderedRegions());
            lastFrame = now;
        }
        return display.Pending() && display.Present(bus, slot, driver, pixels.data(), 2U);
    }
    bool TickDue(std::uint64_t now, bool input, const Shell& shell) noexcept
    {
        const bool moving = shell.IsAnimating() || shell.NeedsContinuousTick();
        if (!input && now - m_lastTick < (moving ? 16U : 1000U))
        {
            return false;
        }
        m_lastTick = now;
        return true;
    }
    bool PaintDue(std::uint64_t now, bool input, const Shell& shell) const noexcept
    {
        return input || !shell.IsAnimating() || now - lastFrame >= 16U;
    }
    bool MaintenanceDue(std::uint64_t now) noexcept { return Due(now, m_maintenance, 1000U); }
    bool BatteryDue(std::uint64_t now) noexcept { return Due(now, m_battery, 2000U); }
    // Run at most one cooperative group per poll. Alternate under sustained load.
    bool ServicesDue(std::uint64_t now) noexcept
    {
        if (m_linkTurn && now >= m_link)
        {
            return false;
        }
        m_linkTurn = Due(now, m_services, 4U);
        return m_linkTurn;
    }
    bool LinkDue(std::uint64_t now) noexcept
    {
        m_linkTurn = false;
        return Due(now, m_link, 4U);
    }

private:
    static bool Due(std::uint64_t now, std::uint64_t& next, std::uint64_t interval) noexcept
    {
        if (now < next)
        {
            return false;
        }
        next = now + interval;
        return true;
    }
    std::uint64_t m_lastTick{}, m_maintenance{}, m_battery{}, m_services{}, m_link{};
    bool m_linkTurn{};
};
} // namespace gbx::system_image::detail
