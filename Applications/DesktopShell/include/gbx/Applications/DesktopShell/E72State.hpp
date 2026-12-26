/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   E72State.hpp
 *
 * Shared shell home-mode, folder, and view navigation enumeration types.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#pragma once

#include <cstdint>

namespace gbx::apps::desktop_shell::e72_ui
{

/// @brief Active home-screen layout mode selector.
enum class E72HomeMode : std::uint8_t
{
    Business = 0U,
    Personal = 1U,
    Basic = 2U,
};

/// @brief Main menu presentation style (icon grid or scrollable list).
enum class E72MenuStyle : std::uint8_t
{
    Grid = 0U,
    List = 1U,
};

/// @brief Navigation folder identifier inside the main application menu.
enum class E72FolderId : std::uint8_t
{
    Root = 0U,
    Office = 1U,
    Media = 2U,
    Games = 3U,
    Emulators = 4U,
    ControlPanel = 5U,
};

} // namespace gbx::apps::desktop_shell::e72_ui
