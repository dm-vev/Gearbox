/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellSerialMonitor.hpp
 *
 * Keep the serial lease tied to the active Terminal view.
 */
#pragma once

#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Applications/Terminal/TerminalLiveSession.hpp"
#include <type_traits>

namespace gbx::apps::desktop_shell::views
{
struct TerminalView
{
    // BuildTerminalNodes accesses the first member through ActiveStateAs.
    terminal::Vt100TerminalCore screen{};
    DesktopShellLiveContext* live{nullptr};

    void Activate(DesktopShellLiveContext* ctx) noexcept
    {
        if (!ctx || !ctx->terminal)
        {
            screen.WriteUtf8(
                "\x1b[32mgbx@tdeck\x1b[0m:~$ uname -a\nGearbox6 bare-metal ESP32-S3\n$ ");
            return;
        }
        if (ctx->terminal->OpenSerialMonitor(115200U).is_ok())
        {
            live = ctx;
            screen.SetActiveTab(terminal::TerminalTab::UartMonitor);
            screen.WriteUtf8("USB serial online at 115200\n");
        }
        else
        {
            screen.WriteUtf8("USB serial unavailable\n");
        }
    }

    ~TerminalView() noexcept
    {
        if (live && live->terminal)
        {
            live->terminal->CloseSerialMonitor();
        }
    }
};
static_assert(std::is_standard_layout_v<TerminalView>);
} // namespace gbx::apps::desktop_shell::views
