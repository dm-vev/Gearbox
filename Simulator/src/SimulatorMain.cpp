/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   SimulatorMain.cpp
 *
 * CLI entrypoint for the host simulator supporting `--headless --smoke-test`,
 * deterministic PPM framebuffer export, virtual SD backing, and optional SDL2
 * interactive presentation of `DesktopShell`.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string_view>

#include "gbx/Api/Input/TouchGestureRecognizer.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Devices/HostSimulatorDevice/VirtualSdStorageDevice.hpp"
#include "gbx/Simulator/HostDirectoryBlockBackend.hpp"
#include "gbx/Simulator/HostSimulatorRunner.hpp"
#include "gbx/Simulator/PpmFrameExporter.hpp"

#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
#include <SDL2/SDL.h>
#endif

namespace
{

using gbx::api::input::TouchGestureRecognizer;
using gbx::api::input::TouchPointSample;
using gbx::apps::desktop_shell::DesktopShell;
using gbx::apps::desktop_shell::ShellInputEvent;
using gbx::apps::desktop_shell::ShellKey;
using gbx::apps::desktop_shell::SystemAction;

constexpr std::uint16_t kWidth = DesktopShell::kDisplayWidth;
constexpr std::uint16_t kHeight = DesktopShell::kDisplayHeight;

struct CliOptions
{
    gbx::simulator::HostSimulatorConfig simConfig{};
    std::string_view dumpPpmPath{}, dumpShellPpmPath{}, sdDirectoryPath{};
};

struct ShellLoopState
{
    bool quitRequested{false}, hasAction{false};
    SystemAction lastAction{SystemAction::PowerOff};
};

void OnShellSystemAction(void* ctx, SystemAction action) noexcept
{
    *static_cast<ShellLoopState*>(ctx) = ShellLoopState{true, true, action};
}

bool ParseArgs(int argc, char** argv, CliOptions& out, bool& exitEarly) noexcept
{
    exitEarly = false;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view arg{argv[i]};
        if (arg == "--headless" || arg == "--smoke-test")
        {
            (arg == "--headless" ? out.simConfig.headless : out.simConfig.smoke_test) = true;
        }
        else if (arg == "--dump-ppm" || arg == "--dump-shell-ppm" || arg == "--sd-dir")
        {
            if ((i + 1) >= argc)
            {
                return std::fprintf(stderr, "gbx_sim: missing value for '%s'\n", argv[i]), false;
            }
            const std::string_view val{argv[++i]};
            (arg == "--dump-ppm"         ? out.dumpPpmPath
             : arg == "--dump-shell-ppm" ? out.dumpShellPpmPath
                                         : out.sdDirectoryPath) = val;
        }
        else if (arg == "--help" || arg == "-h")
        {
            std::printf("Usage: gbx_sim [--headless] [--smoke-test] "
                        "[--dump-ppm p] [--dump-shell-ppm p] [--sd-dir p]\n");
            return exitEarly = true;
        }
        else
        {
            return std::fprintf(stderr, "gbx_sim: unknown argument '%s'\n", argv[i]), false;
        }
    }
    return true;
}

bool InitializeVirtualSd(std::string_view dirPath, gbx::simulator::HostDirectoryBlockBackend& be,
                         gbx::devices::host_simulator::VirtualSdStorageDevice& sd) noexcept
{
    if (dirPath.empty())
    {
        return true;
    }
    if (!be.Open(dirPath, 128U, false).is_ok())
    {
        return std::fprintf(stderr, "gbx_sim: failed to open virtual SD dir\n"), false;
    }
    sd.AttachBackend(&be);
    return sd.initialize().is_ok() && sd.is_media_present();
}

#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
struct TouchInputState
{
    TouchGestureRecognizer recognizer{};
    bool down{false};
    std::int16_t lastX{0}, lastY{0};
};

ShellKey MapSdlKey(SDL_Keycode sym) noexcept
{
    constexpr std::array<std::pair<SDL_Keycode, ShellKey>, 11U> kMap{{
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
        {SDLK_F10, ShellKey::Power},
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

constexpr std::int16_t ClampPx(int v, int maxVal) noexcept
{
    return static_cast<std::int16_t>(v < 0 ? 0 : (v > maxVal ? maxVal : v));
}

void FeedTouch(DesktopShell& shell, TouchInputState& t, SDL_Window* win, bool down, int mx, int my,
               std::uint64_t nowMs) noexcept
{
    int w = kWidth, h = kHeight;
    if (win != nullptr)
    {
        SDL_GetWindowSize(win, &w, &h);
    }
    t.down = down;
    t.lastX = ClampPx(w > 0 ? (mx * kWidth) / w : mx, kWidth - 1);
    t.lastY = ClampPx(h > 0 ? (my * kHeight) / h : my, kHeight - 1);
    shell.HandleTouchGesture(t.recognizer.Update(TouchPointSample{down, t.lastX, t.lastY, nowMs}),
                             nowMs);
}

void DispatchText(DesktopShell& shell, const char* utf8, std::uint64_t nowMs) noexcept
{
    for (std::size_t i = 0U; i < SDL_TEXTINPUTEVENT_TEXT_SIZE && utf8[i] != '\0'; ++i)
    {
        const auto b = static_cast<unsigned char>(utf8[i]);
        if ((b >= 0x20U && b < 0x7FU) || b >= 0x80U)
        {
            shell.HandleInput(ShellInputEvent{ShellKey::Char, static_cast<char>(b), true}, nowMs);
        }
    }
}

void HandleSdlEvent(DesktopShell& shell, ShellLoopState& st, TouchInputState& touch,
                    SDL_Window* win, const SDL_Event& ev, std::uint64_t nowMs, bool& mouse) noexcept
{
    if (ev.type == SDL_QUIT || (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_F12))
    {
        st.quitRequested = true;
    }
    else if (ev.type == SDL_KEYDOWN)
    {
        if (const ShellKey k = MapSdlKey(ev.key.keysym.sym); k != ShellKey::None)
        {
            shell.HandleInput(ShellInputEvent{k, '\0', true}, nowMs);
        }
    }
    else if (ev.type == SDL_TEXTINPUT)
    {
        DispatchText(shell, ev.text.text, nowMs);
    }
    else if ((ev.type == SDL_MOUSEBUTTONDOWN || ev.type == SDL_MOUSEBUTTONUP) &&
             ev.button.button == SDL_BUTTON_LEFT)
    {
        mouse = true;
        FeedTouch(shell, touch, win, ev.type == SDL_MOUSEBUTTONDOWN, ev.button.x, ev.button.y,
                  nowMs);
    }
    else if (ev.type == SDL_MOUSEMOTION && (touch.down || (ev.motion.state & SDL_BUTTON_LMASK)))
    {
        mouse = true;
        FeedTouch(shell, touch, win, true, ev.motion.x, ev.motion.y, nowMs);
    }
    else if (ev.type == SDL_MOUSEWHEEL)
    {
        const int dy = (ev.wheel.direction == SDL_MOUSEWHEEL_FLIPPED) ? -ev.wheel.y : ev.wheel.y;
        const ShellKey k = (dy > 0) ? ShellKey::Up : ShellKey::Down;
        for (int i = 0, n = (dy < 0) ? -dy : dy; i < n && i < 4; ++i)
        {
            shell.HandleInput(ShellInputEvent{k, '\0', true}, nowMs);
        }
    }
}

void RunInteractiveLoop(DesktopShell& shell, ShellLoopState& state, std::span<std::uint16_t> pixels,
                        SDL_Window* win, SDL_Renderer* ren, SDL_Texture* tex) noexcept
{
    SDL_StartTextInput();
    TouchInputState touch{};
    for (std::uint64_t nowMs = 0ULL; !state.quitRequested; nowMs += 16ULL)
    {
        bool sawMouse = false;
        SDL_Event ev{};
        while (SDL_PollEvent(&ev) != 0)
        {
            HandleSdlEvent(shell, state, touch, win, ev, nowMs, sawMouse);
        }
        if (touch.down && !sawMouse)
        {
            shell.HandleTouchGesture(
                touch.recognizer.Update(TouchPointSample{true, touch.lastX, touch.lastY, nowMs}),
                nowMs);
        }
        shell.Tick(nowMs);
        shell.Render(pixels);
        SDL_UpdateTexture(tex, nullptr, pixels.data(), static_cast<int>(kWidth * 2U));
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tex, nullptr, nullptr);
        SDL_RenderPresent(ren);
        SDL_Delay(16U);
    }
    SDL_StopTextInput();
}

int PresentSdl2Shell(DesktopShell& shell, std::span<std::uint16_t> pixels,
                     std::uint8_t scale) noexcept
{
    if (SDL_Init(SDL_INIT_VIDEO) != 0)
    {
        return 1;
    }
    ShellLoopState state{};
    shell.SetSystemActionCallback(OnShellSystemAction, &state);
    auto* win =
        SDL_CreateWindow("Gearbox6 OS Simulator (320x240 RGB565)", SDL_WINDOWPOS_CENTERED,
                         SDL_WINDOWPOS_CENTERED, kWidth * scale, kHeight * scale, SDL_WINDOW_SHOWN);
    auto* ren =
        win ? SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC)
            : nullptr;
    auto* tex = ren ? SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING,
                                        kWidth, kHeight)
                    : nullptr;
    const bool ok = (win && ren && tex);
    if (ok)
    {
        RunInteractiveLoop(shell, state, pixels, win, ren, tex);
    }
    if (tex)
    {
        SDL_DestroyTexture(tex);
    }
    if (ren)
    {
        SDL_DestroyRenderer(ren);
    }
    if (win)
    {
        SDL_DestroyWindow(win);
    }
    SDL_Quit();
    if (ok && state.hasAction)
    {
        std::printf("gbx_sim: system action=%u\n", static_cast<unsigned>(state.lastAction));
    }
    return ok ? 0 : 1;
}
#endif

DesktopShell g_desktopShell{};
std::array<std::uint16_t, DesktopShell::kFramebufferPixels> g_shellPixels{};

} // namespace

int main(int argc, char** argv)
{
    CliOptions opt{};
    bool exitEarly = false;
    if (!ParseArgs(argc, argv, opt, exitEarly) || exitEarly)
    {
        return exitEarly ? 0 : 2;
    }
    gbx::simulator::HostDirectoryBlockBackend sdBackend{};
    gbx::devices::host_simulator::VirtualSdStorageDevice sdDevice{};
    if (!InitializeVirtualSd(opt.sdDirectoryPath, sdBackend, sdDevice))
    {
        return 1;
    }
    gbx::simulator::HostSimulatorRunner runner{};
    const auto result = runner.run_smoke_pipeline();
    if (!result.has_value() || !result.value().all_passed())
    {
        return std::fprintf(stderr, "gbx_sim: smoke pipeline FAILED\n"), 1;
    }
    const auto fb = runner.front_framebuffer();
    const std::span<const std::uint16_t> px{reinterpret_cast<const std::uint16_t*>(fb.data()),
                                            static_cast<std::size_t>(fb.stride_pixels()) *
                                                fb.height()};
    const std::uint32_t crc = gbx::simulator::PpmFrameExporter::ComputeGoldenCrc32(px);
    if (!opt.dumpPpmPath.empty() &&
        !gbx::simulator::PpmFrameExporter::WritePpmFile(opt.dumpPpmPath, fb.width(), fb.height(),
                                                        px, fb.stride_pixels())
             .is_ok())
    {
        return std::fprintf(stderr, "gbx_sim: failed to write PPM dump\n"), 1;
    }
    if (!opt.dumpShellPpmPath.empty())
    {
        g_desktopShell.Render(g_shellPixels);
        if (!gbx::simulator::PpmFrameExporter::WritePpmFile(opt.dumpShellPpmPath, kWidth, kHeight,
                                                            g_shellPixels, kWidth)
                 .is_ok())
        {
            return std::fprintf(stderr, "gbx_sim: failed to write shell PPM dump\n"), 1;
        }
    }
    std::printf("gbx_sim: OK (pixels=%zu, crc32=0x%08x, sd_attached=%d, headless=%d)\n",
                result.value().rendered_non_black_pixels, crc, sdDevice.is_media_present() ? 1 : 0,
                opt.simConfig.headless ? 1 : 0);
#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
    if (!opt.simConfig.headless && !opt.simConfig.smoke_test)
    {
        return PresentSdl2Shell(g_desktopShell, g_shellPixels, opt.simConfig.window_scale);
    }
#endif
    return 0;
}
