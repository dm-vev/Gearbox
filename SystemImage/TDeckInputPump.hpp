/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckInputPump.hpp
 *
 * Pumps trackball hall pulses, I2C keyboard ASCII bytes, and GT911 touch
 * samples into `DesktopShell` input and gesture handlers.
 */

#pragma once

#include <array>
#include <cstdint>

#include "gbx/Api/Input/TouchGestureRecognizer.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"
#include "gbx/Bootloader/Esp32S3/TouchGt911.hpp"

namespace gbx::system_image::detail
{

/// @brief Maps bootloader trackball/button key enum to `DesktopShell` key code.
[[nodiscard]] inline apps::desktop_shell::ShellKey
MapBootInputKey(bootloader::BootInputKey k) noexcept
{
    using apps::desktop_shell::ShellKey;
    constexpr std::array<ShellKey, 8> kMap{
        ShellKey::None,  ShellKey::Up,    ShellKey::Down,  ShellKey::Left,
        ShellKey::Right, ShellKey::Enter, ShellKey::Enter, ShellKey::Back,
    };
    const auto idx = static_cast<std::size_t>(k);
    return (idx < kMap.size()) ? kMap[idx] : ShellKey::None;
}

/// @brief Polls trackball, keyboard, and GT911 touch, forwarding events into `shell`.
/// @return True if any input activity occurred during this poll cycle.
inline bool PumpShellInputs(bootloader::esp32s3::InputTDeck& input,
                            bootloader::esp32s3::TouchGt911& touch,
                            api::input::TouchGestureRecognizer& gesture,
                            apps::desktop_shell::DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    using apps::desktop_shell::ShellKey;
    bool any = false;
    if (const bootloader::BootInputEvent ev = input.PollTrackball(); ev.pressed)
    {
        if (const ShellKey key = MapBootInputKey(ev.key); key != ShellKey::None)
        {
            shell.HandleInput({key, '\0', true}, nowMs);
            any = true;
        }
    }
    bootloader::u8 ascii = 0U;
    if (input.PollRawAscii(ascii))
    {
        const ShellKey key = (ascii == 0x08U || ascii == 0x7FU)   ? ShellKey::Backspace
                             : (ascii == 0x0DU || ascii == 0x0AU) ? ShellKey::Enter
                             : (ascii == 0x1BU)                   ? ShellKey::Back
                             : (ascii == 0x09U)                   ? ShellKey::Tab
                             : (ascii >= 0x20U && ascii < 0x7FU)  ? ShellKey::Char
                                                                  : ShellKey::None;
        if (key != ShellKey::None)
        {
            const char ch = (key == ShellKey::Char) ? static_cast<char>(ascii) : '\0';
            shell.HandleInput({key, ch, true}, nowMs);
        }
        any = true;
    }
    bootloader::esp32s3::TouchRawSample raw{};
    if (touch.Poll(input, static_cast<bootloader::u32>(nowMs), raw))
    {
        if (const auto g = gesture.Update({raw.touched, raw.x, raw.y, nowMs});
            g.kind != api::input::TouchGestureKind::None)
        {
            shell.HandleTouchGesture(g, nowMs);
        }
        any = true;
    }
    return any;
}

} // namespace gbx::system_image::detail
