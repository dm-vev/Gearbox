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

using gbx::apps::desktop_shell::DesktopShell;
using gbx::apps::desktop_shell::ShellInputEvent;
using gbx::apps::desktop_shell::ShellKey;
using gbx::apps::desktop_shell::SystemAction;

constexpr std::uint16_t kWidth = DesktopShell::kDisplayWidth;
constexpr std::uint16_t kHeight = DesktopShell::kDisplayHeight;

struct CliOptions
{
    gbx::simulator::HostSimulatorConfig simConfig{};
    std::string_view dumpPpmPath{};
    std::string_view dumpShellPpmPath{};
    std::string_view sdDirectoryPath{};
};

struct ShellLoopState
{
    bool quitRequested{false};
    SystemAction lastAction{SystemAction::PowerOff};
    bool hasAction{false};
};

void OnShellSystemAction(void* ctx, SystemAction action) noexcept
{
    auto* state = static_cast<ShellLoopState*>(ctx);
    state->lastAction = action;
    state->hasAction = true;
    state->quitRequested = true;
}

bool ParseArgs(int argc, char** argv, CliOptions& outOptions, bool& outExitEarly) noexcept
{
    outExitEarly = false;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view arg{argv[i]};
        if (arg == "--headless")
        {
            outOptions.simConfig.headless = true;
        }
        else if (arg == "--smoke-test")
        {
            outOptions.simConfig.smoke_test = true;
        }
        else if (arg == "--dump-ppm" || arg == "--dump-shell-ppm" || arg == "--sd-dir")
        {
            if ((i + 1) >= argc)
            {
                static_cast<void>(
                    std::fprintf(stderr, "gbx_sim: missing value for '%s'\n", argv[i]));
                return false;
            }
            const std::string_view value{argv[++i]};
            if (arg == "--dump-ppm")
            {
                outOptions.dumpPpmPath = value;
            }
            else if (arg == "--dump-shell-ppm")
            {
                outOptions.dumpShellPpmPath = value;
            }
            else
            {
                outOptions.sdDirectoryPath = value;
            }
        }
        else if (arg == "--help" || arg == "-h")
        {
            static_cast<void>(
                std::printf("Usage: gbx_sim [--headless] [--smoke-test] [--dump-ppm path] "
                            "[--dump-shell-ppm path] [--sd-dir path]\n"));
            outExitEarly = true;
            return true;
        }
        else
        {
            static_cast<void>(std::fprintf(stderr, "gbx_sim: unknown argument '%s'\n", argv[i]));
            return false;
        }
    }
    return true;
}

bool InitializeVirtualSd(std::string_view dirPath,
                         gbx::simulator::HostDirectoryBlockBackend& backend,
                         gbx::devices::host_simulator::VirtualSdStorageDevice& sdDevice) noexcept
{
    if (dirPath.empty())
    {
        return true;
    }
    if (!backend.Open(dirPath, 128U, false).is_ok())
    {
        static_cast<void>(std::fprintf(stderr, "gbx_sim: failed to open virtual SD dir\n"));
        return false;
    }
    sdDevice.AttachBackend(&backend);
    return sdDevice.initialize().is_ok() && sdDevice.is_media_present();
}

#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
ShellKey MapSdlKey(SDL_Keycode sym) noexcept
{
    switch (sym)
    {
    case SDLK_UP:
        return ShellKey::Up;
    case SDLK_DOWN:
        return ShellKey::Down;
    case SDLK_LEFT:
        return ShellKey::Left;
    case SDLK_RIGHT:
        return ShellKey::Right;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
        return ShellKey::Enter;
    case SDLK_ESCAPE:
        return ShellKey::Back;
    case SDLK_BACKSPACE:
        return ShellKey::Backspace;
    case SDLK_TAB:
        return ShellKey::Tab;
    case SDLK_F1:
        return ShellKey::Menu;
    case SDLK_F10:
        return ShellKey::Power;
    default:
        return ShellKey::None;
    }
}

void RunInteractiveLoop(DesktopShell& shell, ShellLoopState& state, std::span<std::uint16_t> pixels,
                        SDL_Renderer* renderer, SDL_Texture* texture) noexcept
{
    SDL_StartTextInput();
    std::uint64_t nowMs = 0ULL;
    while (!state.quitRequested)
    {
        SDL_Event ev{};
        while (SDL_PollEvent(&ev) != 0)
        {
            if (ev.type == SDL_QUIT || (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_F12))
            {
                state.quitRequested = true;
            }
            else if (ev.type == SDL_KEYDOWN)
            {
                const ShellKey mapped = MapSdlKey(ev.key.keysym.sym);
                if (mapped != ShellKey::None)
                {
                    shell.HandleInput(ShellInputEvent{mapped, '\0', true}, nowMs);
                }
            }
            else if (ev.type == SDL_TEXTINPUT && ev.text.text[0] != '\0')
            {
                const char ch = ev.text.text[0];
                if (ch >= 0x20 && ch < 0x7F)
                {
                    shell.HandleInput(ShellInputEvent{ShellKey::Char, ch, true}, nowMs);
                }
            }
        }
        shell.Tick(nowMs);
        shell.Render(pixels);
        static_cast<void>(
            SDL_UpdateTexture(texture, nullptr, pixels.data(), static_cast<int>(kWidth * 2U)));
        static_cast<void>(SDL_RenderClear(renderer));
        static_cast<void>(SDL_RenderCopy(renderer, texture, nullptr, nullptr));
        SDL_RenderPresent(renderer);
        SDL_Delay(16U);
        nowMs += 16ULL;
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
    const int winW = static_cast<int>(kWidth) * static_cast<int>(scale);
    const int winH = static_cast<int>(kHeight) * static_cast<int>(scale);
    SDL_Window* window =
        SDL_CreateWindow("Gearbox6 OS Simulator (320x240 RGB565)", SDL_WINDOWPOS_CENTERED,
                         SDL_WINDOWPOS_CENTERED, winW, winH, SDL_WINDOW_SHOWN);
    SDL_Renderer* renderer =
        (window != nullptr)
            ? SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC)
            : nullptr;
    SDL_Texture* texture =
        (renderer != nullptr)
            ? SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING,
                                static_cast<int>(kWidth), static_cast<int>(kHeight))
            : nullptr;
    if (window == nullptr || renderer == nullptr || texture == nullptr)
    {
        if (texture != nullptr)
        {
            SDL_DestroyTexture(texture);
        }
        if (renderer != nullptr)
        {
            SDL_DestroyRenderer(renderer);
        }
        if (window != nullptr)
        {
            SDL_DestroyWindow(window);
        }
        SDL_Quit();
        return 1;
    }
    RunInteractiveLoop(shell, state, pixels, renderer, texture);
    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    if (state.hasAction)
    {
        static_cast<void>(
            std::printf("gbx_sim: system action=%u\n", static_cast<unsigned>(state.lastAction)));
    }
    return 0;
}
#endif

DesktopShell g_desktopShell{};
std::array<std::uint16_t, DesktopShell::kFramebufferPixels> g_shellPixels{};

} // namespace

int main(int argc, char** argv)
{
    CliOptions options{};
    bool exitEarly = false;
    if (!ParseArgs(argc, argv, options, exitEarly))
    {
        return 2;
    }
    if (exitEarly)
    {
        return 0;
    }
    gbx::simulator::HostDirectoryBlockBackend sdBackend{};
    gbx::devices::host_simulator::VirtualSdStorageDevice sdDevice{};
    if (!InitializeVirtualSd(options.sdDirectoryPath, sdBackend, sdDevice))
    {
        return 1;
    }
    gbx::simulator::HostSimulatorRunner runner{};
    const auto result = runner.run_smoke_pipeline();
    if (!result.has_value() || !result.value().all_passed())
    {
        static_cast<void>(std::fprintf(stderr, "gbx_sim: smoke pipeline FAILED\n"));
        return 1;
    }
    const auto fb = runner.front_framebuffer();
    const auto pixelRaw =
        std::span<const std::uint16_t>{reinterpret_cast<const std::uint16_t*>(fb.data()),
                                       static_cast<std::size_t>(fb.stride_pixels()) * fb.height()};
    const std::uint32_t frameCrc = gbx::simulator::PpmFrameExporter::ComputeGoldenCrc32(pixelRaw);
    if (!options.dumpPpmPath.empty() &&
        !gbx::simulator::PpmFrameExporter::WritePpmFile(options.dumpPpmPath, fb.width(),
                                                        fb.height(), pixelRaw, fb.stride_pixels())
             .is_ok())
    {
        static_cast<void>(std::fprintf(stderr, "gbx_sim: failed to write PPM dump\n"));
        return 1;
    }
    if (!options.dumpShellPpmPath.empty())
    {
        g_desktopShell.Render(g_shellPixels);
        if (!gbx::simulator::PpmFrameExporter::WritePpmFile(options.dumpShellPpmPath, kWidth,
                                                            kHeight, g_shellPixels, kWidth)
                 .is_ok())
        {
            static_cast<void>(std::fprintf(stderr, "gbx_sim: failed to write shell PPM dump\n"));
            return 1;
        }
    }
    const gbx::simulator::HostSimulatorReport& rep = result.value();
    static_cast<void>(
        std::printf("gbx_sim: OK (pixels=%zu, crc32=0x%08x, sd_attached=%d, headless=%d)\n",
                    rep.rendered_non_black_pixels, frameCrc, sdDevice.is_media_present() ? 1 : 0,
                    options.simConfig.headless ? 1 : 0));
    if (options.simConfig.headless || options.simConfig.smoke_test)
    {
        return 0;
    }
#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
    return PresentSdl2Shell(g_desktopShell, g_shellPixels, options.simConfig.window_scale);
#else
    return 0;
#endif
}
