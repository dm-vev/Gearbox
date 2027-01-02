/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   SimulatorSdl2Input.cpp
 *
 * SDL2 mouse-to-touch coordinate mapping, wheel scrolling, UTF-8 text input,
 * clipboard paste (`Ctrl+V`), shortcuts (`F1`..`F12`), and PPM screenshot
 * export for `SimulatorSdl2Frontend`.
 */

#include "gbx/Simulator/HostOsRuntime.hpp"
#include "gbx/Simulator/PpmFrameExporter.hpp"

#include <array>
#include <cstdint>
#include <cstdio>

#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
#include <SDL2/SDL.h>

namespace gbx::simulator::sdl_detail
{

constexpr int kFbW = apps::desktop_shell::DesktopShell::kDisplayWidth;
constexpr int kFbH = apps::desktop_shell::DesktopShell::kDisplayHeight;

struct TouchState
{
    api::input::TouchGestureRecognizer recognizer{};
    bool down{false};
    std::int16_t lastX{0};
    std::int16_t lastY{0};
};

struct FrontendState
{
    bool quit{false};
    std::uint32_t shotCounter{0U};
    TouchState touch{};
};

bool DispatchBootModeEvent(HostOsRuntime& os, const SDL_Event& ev, std::uint64_t nowMs) noexcept;

namespace
{

using gbx::api::input::TouchPointSample;
using gbx::apps::desktop_shell::ShellInputEvent;
using gbx::apps::desktop_shell::ShellKey;

constexpr std::int16_t ClampPx(int v, int maxVal) noexcept
{
    return static_cast<std::int16_t>(v < 0 ? 0 : (v > maxVal ? maxVal : v));
}

SDL_Rect ComputeVp(int winW, int winH) noexcept
{
    if (winW <= 0 || winH <= 0)
    {
        return {0, 0, kFbW, kFbH};
    }
    if ((winW * kFbH) > (winH * kFbW))
    {
        const int drawW = (winH * kFbW) / kFbH;
        return {(winW - drawW) / 2, 0, drawW, winH};
    }
    const int drawH = (winW * kFbH) / kFbW;
    return {0, (winH - drawH) / 2, winW, drawH};
}

bool MapWindowPoint(SDL_Window* win, int mx, int my, std::int16_t& outX,
                    std::int16_t& outY) noexcept
{
    int winW = kFbW;
    int winH = kFbH;
    if (win != nullptr)
    {
        SDL_GetWindowSize(win, &winW, &winH);
    }
    const SDL_Rect vp = ComputeVp(winW, winH);
    if (vp.w <= 0 || vp.h <= 0)
    {
        return false;
    }
    outX = ClampPx(((mx - vp.x) * kFbW) / vp.w, kFbW - 1);
    outY = ClampPx(((my - vp.y) * kFbH) / vp.h, kFbH - 1);
    return true;
}

ShellKey MapSdlKey(SDL_Keycode sym) noexcept
{
    constexpr std::array<std::pair<SDL_Keycode, ShellKey>, 10U> kMap{{
        {SDLK_UP, ShellKey::Up},
        {SDLK_DOWN, ShellKey::Down},
        {SDLK_LEFT, ShellKey::Left},
        {SDLK_RIGHT, ShellKey::Right},
        {SDLK_RETURN, ShellKey::Enter},
        {SDLK_KP_ENTER, ShellKey::Enter},
        {SDLK_ESCAPE, ShellKey::Back},
        {SDLK_BACKSPACE, ShellKey::Backspace},
        {SDLK_TAB, ShellKey::Tab},
        {SDLK_F1, ShellKey::Menu},
    }};
    for (const auto& [code, key] : kMap)
    {
        if (sym == code)
        {
            return key;
        }
    }
    return ShellKey::None;
}

void DispatchUtf8Text(HostOsRuntime& os, const char* utf8, std::uint64_t nowMs) noexcept
{
    if (utf8 == nullptr)
    {
        return;
    }
    os.NotifyUserInput(nowMs);
    for (std::size_t i = 0U; utf8[i] != '\0' && i < 256U; ++i)
    {
        const auto b = static_cast<unsigned char>(utf8[i]);
        if ((b >= 0x20U && b < 0x7FU) || b >= 0x80U)
        {
            os.Shell().HandleInput(ShellInputEvent{ShellKey::Char, static_cast<char>(b), true},
                                   nowMs);
        }
    }
}

void SaveScreenshot(HostOsRuntime& os, std::uint32_t& counter) noexcept
{
    std::array<char, 64U> path{};
    (void)std::snprintf(path.data(), path.size(), "gbx_host_shot_%03u.ppm", counter++);
    const auto px = os.FramebufferPixels();
    if (PpmFrameExporter::WritePpmFile(path.data(), kFbW, kFbH, px, kFbW).is_ok())
    {
        (void)std::printf("gbx_sim: saved screenshot %s\n", path.data());
    }
    else
    {
        (void)std::fprintf(stderr, "gbx_sim: failed to save screenshot %s\n", path.data());
    }
}

bool HandleGlobalHotkey(HostOsRuntime& os, FrontendState& st, SDL_Keycode sym,
                        std::uint64_t nowMs) noexcept
{
    if (sym == SDLK_F12)
    {
        st.quit = true;
    }
    else if (sym == SDLK_F11)
    {
        SaveScreenshot(os, st.shotCounter);
    }
    else if (sym == SDLK_F5)
    {
        (void)std::printf("gbx_sim: in-place reboot requested (F5)\n");
        (void)os.RebootInPlace(nowMs);
        (void)os.AudioBridge().OpenSdlAudio();
    }
    else if (sym == SDLK_F6)
    {
        os.ToggleGps();
        (void)std::printf("gbx_sim: simulated GPS %s\n", os.IsGpsEnabled() ? "ON" : "OFF");
    }
    else if (sym == SDLK_F7)
    {
        os.EnterBootMode(HostBootMode::Recovery, nowMs);
    }
    else if (sym == SDLK_F8)
    {
        os.EnterBootMode(HostBootMode::Fastboot, nowMs);
    }
    else
    {
        return false;
    }
    return true;
}

void HandleKeyDown(HostOsRuntime& os, FrontendState& st, const SDL_KeyboardEvent& kev,
                   std::uint64_t nowMs) noexcept
{
    const SDL_Keycode sym = kev.keysym.sym;
    if (HandleGlobalHotkey(os, st, sym, nowMs))
    {
        return;
    }
    if (os.IsSleeping())
    {
        os.NotifyUserInput(nowMs);
        return;
    }
    if (sym == SDLK_F2)
    {
        os.ToggleImeLayout(nowMs);
    }
    else if (sym == SDLK_F9)
    {
        os.NotifyUserInput(nowMs);
        os.Shell().LockScreen(nowMs);
    }
    else if (sym == SDLK_F10)
    {
        os.NotifyUserInput(nowMs);
        os.Shell().OpenPowerMenu(nowMs);
    }
    else if (sym == SDLK_v && (kev.keysym.mod & KMOD_CTRL) != 0)
    {
        if (char* clip = SDL_GetClipboardText(); clip != nullptr)
        {
            DispatchUtf8Text(os, clip, nowMs);
            SDL_free(clip);
        }
    }
    else if (const ShellKey k = MapSdlKey(sym); k != ShellKey::None)
    {
        os.NotifyUserInput(nowMs);
        os.Shell().HandleInput(ShellInputEvent{k, '\0', true}, nowMs);
    }
}

void FeedTouch(HostOsRuntime& os, TouchState& t, SDL_Window* win, bool down, int mx, int my,
               std::uint64_t nowMs) noexcept
{
    if (!MapWindowPoint(win, mx, my, t.lastX, t.lastY))
    {
        return;
    }
    t.down = down;
    os.Shell().HandleTouchGesture(
        t.recognizer.Update(TouchPointSample{down, t.lastX, t.lastY, nowMs}), nowMs);
}

void HandleMouseButton(HostOsRuntime& os, TouchState& touch, SDL_Window* win,
                       const SDL_MouseButtonEvent& btn, bool down, std::uint64_t nowMs,
                       bool& sawMouse) noexcept
{
    if (down && os.IsSleeping())
    {
        os.NotifyUserInput(nowMs);
        return;
    }
    if (btn.button == SDL_BUTTON_LEFT)
    {
        sawMouse = true;
        os.NotifyUserInput(nowMs);
        FeedTouch(os, touch, win, down, btn.x, btn.y, nowMs);
    }
    else if (down && btn.button == SDL_BUTTON_RIGHT)
    {
        os.NotifyUserInput(nowMs);
        os.Shell().HandleInput(ShellInputEvent{ShellKey::Back, '\0', true}, nowMs);
    }
    else if (down && btn.button == SDL_BUTTON_MIDDLE)
    {
        os.NotifyUserInput(nowMs);
        os.Shell().HandleInput(ShellInputEvent{ShellKey::Menu, '\0', true}, nowMs);
    }
}

} // namespace

void HandleSdlEvent(HostOsRuntime& os, FrontendState& st, SDL_Window* win, const SDL_Event& ev,
                    std::uint64_t nowMs, bool& sawMouse) noexcept
{
    if (ev.type == SDL_QUIT)
    {
        st.quit = true;
        return;
    }
    if (ev.type == SDL_KEYDOWN && HandleGlobalHotkey(os, st, ev.key.keysym.sym, nowMs))
    {
        return;
    }
    if (DispatchBootModeEvent(os, ev, nowMs))
    {
        return;
    }
    if (ev.type == SDL_KEYDOWN)
    {
        HandleKeyDown(os, st, ev.key, nowMs);
    }
    else if (ev.type == SDL_TEXTINPUT && !os.IsSleeping())
    {
        DispatchUtf8Text(os, ev.text.text, nowMs);
    }
    else if (ev.type == SDL_MOUSEBUTTONDOWN || ev.type == SDL_MOUSEBUTTONUP)
    {
        HandleMouseButton(os, st.touch, win, ev.button, ev.type == SDL_MOUSEBUTTONDOWN, nowMs,
                          sawMouse);
    }
    else if (ev.type == SDL_MOUSEMOTION && !os.IsSleeping() &&
             (st.touch.down || (ev.motion.state & SDL_BUTTON_LMASK)))
    {
        sawMouse = true;
        os.NotifyUserInput(nowMs);
        FeedTouch(os, st.touch, win, true, ev.motion.x, ev.motion.y, nowMs);
    }
    else if (ev.type == SDL_MOUSEWHEEL && !os.IsSleeping())
    {
        os.NotifyUserInput(nowMs);
        const int dy = (ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) ? -ev.wheel.y : ev.wheel.y;
        const ShellKey k = (dy > 0) ? ShellKey::Up : ShellKey::Down;
        for (int i = 0, n = (dy < 0) ? -dy : dy; i < n && i < 4; ++i)
        {
            os.Shell().HandleInput(ShellInputEvent{k, '\0', true}, nowMs);
        }
    }
}

} // namespace gbx::simulator::sdl_detail
#endif
