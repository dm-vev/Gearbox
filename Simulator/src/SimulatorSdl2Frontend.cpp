/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   SimulatorSdl2Frontend.cpp
 *
 * Pixel-perfect resizable SDL2 window loop and viewport scaling for
 * `HostOsRuntime`. Input dispatch lives in `SimulatorSdl2Input.cpp`.
 */

#include "gbx/Simulator/SimulatorSdl2Frontend.hpp"

#include <cstdint>
#include <cstdio>

#include "gbx/Api/Input/TouchGestureRecognizer.hpp"

#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
#include <SDL2/SDL.h>
#endif

namespace gbx::simulator
{

#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
namespace sdl_detail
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

SDL_Rect ComputeViewportRect(int winW, int winH) noexcept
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

void HandleSdlEvent(HostOsRuntime& os, FrontendState& st, SDL_Window* win, const SDL_Event& ev,
                    std::uint64_t nowMs, bool& sawMouse) noexcept;
} // namespace sdl_detail

namespace
{

void PresentFrame(HostOsRuntime& os, SDL_Window* win, SDL_Renderer* ren, SDL_Texture* tex) noexcept
{
    int winW = sdl_detail::kFbW;
    int winH = sdl_detail::kFbH;
    SDL_GetWindowSize(win, &winW, &winH);
    const SDL_Rect vp = sdl_detail::ComputeViewportRect(winW, winH);
    const auto px = os.FramebufferPixels();
    SDL_UpdateTexture(tex, nullptr, px.data(), sdl_detail::kFbW * 2);
    SDL_SetRenderDrawColor(ren, 12, 14, 18, 255);
    SDL_RenderClear(ren);
    SDL_RenderCopy(ren, tex, nullptr, &vp);
    if (os.IsSleeping())
    {
        SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 215);
        SDL_RenderFillRect(ren, &vp);
    }
    SDL_RenderPresent(ren);
}

const char* WindowTitleForMode(HostBootMode mode) noexcept
{
    if (mode == HostBootMode::Recovery)
    {
        return "Gearbox6 OS — Host Simulator [RECOVERY]";
    }
    if (mode == HostBootMode::Fastboot)
    {
        return "Gearbox6 OS — Host Simulator [FASTBOOT]";
    }
    return "Gearbox6 OS — Host Simulator (T-Deck Plus Parity)";
}

void RunEventLoop(HostOsRuntime& os, SDL_Window* win, SDL_Renderer* ren, SDL_Texture* tex) noexcept
{
    SDL_StartTextInput();
    sdl_detail::FrontendState st{};
    HostBootMode lastMode = os.ActiveMode();
    SDL_SetWindowTitle(win, WindowTitleForMode(lastMode));
    while (!st.quit)
    {
        const std::uint64_t nowMs = SDL_GetTicks64();
        bool sawMouse = false;
        SDL_Event ev{};
        while (SDL_PollEvent(&ev) != 0)
        {
            sdl_detail::HandleSdlEvent(os, st, win, ev, nowMs, sawMouse);
        }
        if (st.touch.down && !sawMouse && !os.IsSleeping() &&
            os.ActiveMode() == HostBootMode::NormalOs)
        {
            os.Shell().HandleTouchGesture(st.touch.recognizer.Update(api::input::TouchPointSample{
                                              true, st.touch.lastX, st.touch.lastY, nowMs}),
                                          nowMs);
        }
        if (os.IsRebootRequested())
        {
            (void)std::printf("gbx_sim: rebooting OS in-place...\n");
            (void)os.RebootInPlace(nowMs);
            (void)os.AudioBridge().OpenSdlAudio();
            st.touch = sdl_detail::TouchState{};
        }
        if (os.IsExitRequested())
        {
            (void)std::printf("gbx_sim: system action=%u\n",
                              static_cast<unsigned>(os.LastSystemAction()));
            break;
        }
        os.Tick(nowMs);
        if (os.ActiveMode() != lastMode)
        {
            lastMode = os.ActiveMode();
            SDL_SetWindowTitle(win, WindowTitleForMode(lastMode));
            st.touch = sdl_detail::TouchState{};
        }
        os.Render();
        PresentFrame(os, win, ren, tex);
        SDL_Delay(16U);
    }
    SDL_StopTextInput();
}

} // namespace

int RunSdl2HostFrontend(HostOsRuntime& os, std::uint8_t scale) noexcept
{
    if (SDL_Init(SDL_INIT_VIDEO) != 0)
    {
        (void)std::fprintf(stderr, "gbx_sim: SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    const int s = (scale >= 1U && scale <= 6U) ? static_cast<int>(scale) : 3;
    auto* win =
        SDL_CreateWindow("Gearbox6 OS — Host Simulator (T-Deck Plus Parity)",
                         SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, sdl_detail::kFbW * s,
                         sdl_detail::kFbH * s, SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
    auto* ren =
        win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC)
            : nullptr;
    if (ren == nullptr && win != nullptr)
    {
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    }
    auto* tex = ren ? SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING,
                                        sdl_detail::kFbW, sdl_detail::kFbH)
                    : nullptr;
    const bool ok = (win != nullptr && ren != nullptr && tex != nullptr);
    if (ok)
    {
        (void)os.AudioBridge().OpenSdlAudio();
        SDL_SetWindowMinimumSize(win, sdl_detail::kFbW, sdl_detail::kFbH);
        RunEventLoop(os, win, ren, tex);
        os.AudioBridge().CloseSdlAudio();
    }
    if (tex != nullptr)
    {
        SDL_DestroyTexture(tex);
    }
    if (ren != nullptr)
    {
        SDL_DestroyRenderer(ren);
    }
    if (win != nullptr)
    {
        SDL_DestroyWindow(win);
    }
    SDL_Quit();
    return ok ? 0 : 1;
}
#else
int RunSdl2HostFrontend(HostOsRuntime&, std::uint8_t) noexcept
{
    (void)std::fprintf(stderr, "gbx_sim: built without SDL2 support\n");
    return 1;
}
#endif

} // namespace gbx::simulator
