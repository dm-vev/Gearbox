/*
 * Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
 * Layer: Layer 4 — World1 Applications | Module: GbxApplications (DesktopShell)
 * File: DesktopShellEmulatorSession.hpp
 */
#pragma once
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/Emulators/EmulatorLiveRuntime.hpp"
#include "gbx/Applications/Emulators/NesVm.hpp"

namespace gbx::apps::desktop_shell::views
{
struct NesSession
{
    emulators::NesVm vm{};
    emulators::NesBankedCartridge cart{};
};
static_assert(std::is_standard_layout_v<NesSession>);
void InitLiveBrowser(DesktopShell& sh, bool next = false) noexcept;
void BuildLiveBrowser(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept;
void HandleLiveInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept;
void TickLiveEmulator(DesktopShell& sh, std::uint64_t nowMs) noexcept;
void CloseLiveEmulator(DesktopShell& sh) noexcept;
[[nodiscard]] bool MountLiveRom(DesktopShell& sh, emulators::EmulatorLiveLibrary& lib,
                                std::size_t index) noexcept;
[[nodiscard]] bool FlushBattery(emulators::EmulatorLiveLibrary& lib) noexcept;
[[nodiscard]] bool TransferState(DesktopShell& sh, emulators::EmulatorLiveLibrary& lib,
                                 bool save) noexcept;
void BindEmulatorAudio(DesktopShell& sh, emulators::EmulatorLiveLibrary& lib) noexcept;
[[nodiscard]] std::size_t BrowserStart(std::size_t cursor) noexcept;
} // namespace gbx::apps::desktop_shell::views
