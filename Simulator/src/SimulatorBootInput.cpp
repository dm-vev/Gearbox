/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   SimulatorBootInput.cpp
 *
 * SDL2 input mapping for interactive Recovery and Fastboot modes inside the
 * host simulator window.
 */

#include "gbx/Simulator/HostOsRuntime.hpp"

#include <array>
#include <cstdint>

#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
#include <SDL2/SDL.h>

namespace gbx::simulator::sdl_detail
{
namespace
{

bootloader::BootInputKey MapBootKey(SDL_Keycode sym) noexcept
{
    constexpr std::array<std::pair<SDL_Keycode, bootloader::BootInputKey>, 8U> kBootMap{{
        {SDLK_UP, bootloader::BootInputKey::Up},
        {SDLK_DOWN, bootloader::BootInputKey::Down},
        {SDLK_LEFT, bootloader::BootInputKey::Left},
        {SDLK_RIGHT, bootloader::BootInputKey::Right},
        {SDLK_RETURN, bootloader::BootInputKey::Enter},
        {SDLK_KP_ENTER, bootloader::BootInputKey::Enter},
        {SDLK_ESCAPE, bootloader::BootInputKey::Back},
        {SDLK_BACKSPACE, bootloader::BootInputKey::Back},
    }};
    for (const auto& [code, key] : kBootMap)
    {
        if (sym == code)
        {
            return key;
        }
    }
    return bootloader::BootInputKey::None;
}

} // namespace

bool DispatchBootModeEvent(HostOsRuntime& os, const SDL_Event& ev, std::uint64_t nowMs) noexcept
{
    if (os.ActiveMode() == HostBootMode::NormalOs)
    {
        return false;
    }
    const auto ts = static_cast<std::uint32_t>(nowMs);
    if (ev.type == SDL_KEYDOWN || ev.type == SDL_KEYUP)
    {
        const auto bk = MapBootKey(ev.key.keysym.sym);
        if (bk != bootloader::BootInputKey::None)
        {
            os.HandleBootInput(
                bootloader::BootInputEvent{bk, ev.type == SDL_KEYDOWN, ev.key.repeat != 0, ts},
                nowMs);
        }
        return true;
    }
    if (ev.type == SDL_MOUSEBUTTONDOWN || ev.type == SDL_MOUSEBUTTONUP)
    {
        const bool down = (ev.type == SDL_MOUSEBUTTONDOWN);
        if (ev.button.button == SDL_BUTTON_LEFT)
        {
            os.HandleBootInput(
                bootloader::BootInputEvent{bootloader::BootInputKey::Enter, down, false, ts},
                nowMs);
        }
        else if (down && ev.button.button == SDL_BUTTON_RIGHT)
        {
            os.HandleBootInput(
                bootloader::BootInputEvent{bootloader::BootInputKey::Back, true, false, ts}, nowMs);
        }
        return true;
    }
    if (ev.type == SDL_MOUSEWHEEL)
    {
        const int dy = (ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) ? -ev.wheel.y : ev.wheel.y;
        const auto bk = (dy > 0) ? bootloader::BootInputKey::Up : bootloader::BootInputKey::Down;
        os.HandleBootInput(bootloader::BootInputEvent{bk, true, false, ts}, nowMs);
        return true;
    }
    return ev.type == SDL_TEXTINPUT || ev.type == SDL_MOUSEMOTION;
}

} // namespace gbx::simulator::sdl_detail
#endif
