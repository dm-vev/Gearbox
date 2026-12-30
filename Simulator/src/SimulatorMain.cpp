/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Simulator — Host Linux Harness
 * Module: gbx_sim
 * File:   SimulatorMain.cpp
 *
 * CLI entrypoint for the full-parity host simulator supporting interactive
 * SDL2 execution of `HostOsRuntime`, `--parity-check` automated verification,
 * `--headless --smoke-test`, persistent `--state-dir` / `--sd-dir`, and PPM export.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <new>
#include <span>
#include <string_view>

#include "TDeckShellPersistence.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Simulator/HostOsRuntime.hpp"
#include "gbx/Simulator/HostSimulatorRunner.hpp"
#include "gbx/Simulator/PpmFrameExporter.hpp"
#include "gbx/Simulator/SimulatorSdl2Frontend.hpp"

namespace
{

using gbx::apps::desktop_shell::DesktopShell;
using gbx::apps::desktop_shell::LiveWifiScanEntry;
using gbx::simulator::HostOsConfig;
using gbx::simulator::HostOsRuntime;
using gbx::simulator::PpmFrameExporter;

constexpr std::uint16_t kWidth = DesktopShell::kDisplayWidth;
constexpr std::uint16_t kHeight = DesktopShell::kDisplayHeight;

struct CliOptions
{
    bool headless{false};
    bool smokeTest{false};
    bool parityCheck{false};
    bool skipOobe{false};
    bool resetOobe{false};
    std::uint8_t scale{3U};
    std::string_view dumpPpmPath{};
    std::string_view dumpShellPpmPath{};
    std::string_view stateDir{".gbx_host_state"};
    std::string_view sdDir{};
};

alignas(HostOsRuntime) std::array<std::uint8_t, sizeof(HostOsRuntime)> g_hostOsStorage{};

HostOsRuntime* CreateStaticHostOs() noexcept
{
    return new (g_hostOsStorage.data()) HostOsRuntime();
}

void PrintUsage() noexcept
{
    (void)std::printf(
        "Usage: gbx_sim [options]\n"
        "  --state-dir <path>      Persistent /flash & default /sd dir (default .gbx_host_state)\n"
        "  --sd-dir <path>         Override virtual FAT32 SD directory\n"
        "  --scale <1..6>          SDL2 window integer scale (default 3 -> 960x720)\n"
        "  --skip-oobe             Mark Setup Wizard done and jump to Home\n"
        "  --reset-oobe            Reset Setup Wizard flag and launch OOBE\n"
        "  --parity-check          Run automated full-parity host OS boot/reboot check\n"
        "  --headless              Skip SDL2 window\n"
        "  --smoke-test            Run lightweight HostSimulatorRunner smoke pipeline\n"
        "  --dump-ppm <path>       Write smoke framebuffer PPM\n"
        "  --dump-shell-ppm <path> Write full-parity DesktopShell PPM\n");
}

bool ParseScale(std::string_view text, std::uint8_t& outScale) noexcept
{
    if (text.size() != 1U || text[0U] < '1' || text[0U] > '6')
    {
        return false;
    }
    outScale = static_cast<std::uint8_t>(text[0U] - '0');
    return true;
}

bool ParseArgs(int argc, char** argv, CliOptions& out, bool& exitEarly) noexcept
{
    exitEarly = false;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view arg{argv[i]};
        if (arg == "--headless")
        {
            out.headless = true;
        }
        else if (arg == "--smoke-test")
        {
            out.smokeTest = true;
        }
        else if (arg == "--parity-check")
        {
            out.parityCheck = true;
        }
        else if (arg == "--skip-oobe")
        {
            out.skipOobe = true;
        }
        else if (arg == "--reset-oobe")
        {
            out.resetOobe = true;
        }
        else if (arg == "--help" || arg == "-h")
        {
            PrintUsage();
            return exitEarly = true;
        }
        else if (arg == "--dump-ppm" || arg == "--dump-shell-ppm" || arg == "--sd-dir" ||
                 arg == "--state-dir" || arg == "--scale")
        {
            if ((i + 1) >= argc)
            {
                (void)std::fprintf(stderr, "gbx_sim: missing value for '%s'\n", argv[i]);
                return false;
            }
            const std::string_view val{argv[++i]};
            if (arg == "--scale")
            {
                if (!ParseScale(val, out.scale))
                {
                    (void)std::fprintf(stderr, "gbx_sim: invalid --scale (expected 1..6)\n");
                    return false;
                }
            }
            else if (arg == "--dump-ppm")
            {
                out.dumpPpmPath = val;
            }
            else if (arg == "--dump-shell-ppm")
            {
                out.dumpShellPpmPath = val;
            }
            else if (arg == "--state-dir")
            {
                out.stateDir = val;
            }
            else
            {
                out.sdDir = val;
            }
        }
        else
        {
            (void)std::fprintf(stderr, "gbx_sim: unknown argument '%s'\n", argv[i]);
            return false;
        }
    }
    return true;
}

int RunParityCheck(HostOsRuntime& os, const HostOsConfig& cfg) noexcept
{
    if (!os.Boot(cfg, 1000ULL))
    {
        (void)std::fprintf(stderr, "gbx_sim: parity boot FAILED\n");
        return 1;
    }
    const auto h1 = os.QueryHealth();
    if (!h1.booted || !h1.flashMounted || !h1.sdMounted || !h1.all18Bound ||
        h1.daemonsStarted != gbx::system_image::TDeckLiveServices::kDaemonCount)
    {
        (void)std::fprintf(stderr,
                           "gbx_sim: parity health FAILED (flash=%d sd=%d daemons=%zu b18=%d)\n",
                           h1.flashMounted ? 1 : 0, h1.sdMounted ? 1 : 0, h1.daemonsStarted,
                           h1.all18Bound ? 1 : 0);
        return 1;
    }
    std::array<LiveWifiScanEntry, 8U> aps{};
    std::size_t apCount = 0U;
    auto& ctx = os.LiveContext();
    const bool wifiOk = (ctx.scanWifiNetworks != nullptr) &&
                        ctx.scanWifiNetworks(ctx.hostCtx, aps.data(), aps.size(), apCount) &&
                        apCount > 0U;
    if (!wifiOk)
    {
        (void)std::fprintf(stderr, "gbx_sim: parity Wi-Fi scan FAILED\n");
        return 1;
    }
    auto snap = os.Shell().BuildSettingsSnapshot();
    snap.oobeCompleted = true;
    (void)snap.theme.assign("daylight");
    os.Shell().ApplyPersistedSettings(snap);
    os.Shell().NotifySettingsChanged();
    os.SyncStorage();
    if (!os.RebootInPlace(2000ULL))
    {
        (void)std::fprintf(stderr, "gbx_sim: parity reboot FAILED\n");
        return 1;
    }
    const auto h2 = os.QueryHealth();
    if (!h2.oobeCompleted)
    {
        (void)std::fprintf(stderr, "gbx_sim: parity OOBE persistence FAILED\n");
        return 1;
    }
    os.Render();
    const auto px = os.FramebufferPixels();
    std::size_t nonBlack = 0U;
    for (const std::uint16_t p : px)
    {
        if (p != 0U)
        {
            ++nonBlack;
        }
    }
    if (nonBlack == 0U)
    {
        (void)std::fprintf(stderr, "gbx_sim: parity framebuffer blank\n");
        return 1;
    }
    (void)std::printf(
        "gbx_sim parity OK (daemons=%zu, b18=%d, flash=%d, sd=%d, wifi=%zu, oobe=%d, px=%zu)\n",
        h2.daemonsStarted, h2.all18Bound ? 1 : 0, h2.flashMounted ? 1 : 0, h2.sdMounted ? 1 : 0,
        apCount, h2.oobeCompleted ? 1 : 0, nonBlack);
    return 0;
}

int RunSmokeMode(const CliOptions& opt) noexcept
{
    gbx::simulator::HostSimulatorRunner runner{};
    const auto result = runner.run_smoke_pipeline();
    if (!result.has_value() || !result.value().all_passed())
    {
        (void)std::fprintf(stderr, "gbx_sim: smoke pipeline FAILED\n");
        return 1;
    }
    const auto fb = runner.front_framebuffer();
    const std::span<const std::uint16_t> px{reinterpret_cast<const std::uint16_t*>(fb.data()),
                                            static_cast<std::size_t>(fb.stride_pixels()) *
                                                fb.height()};
    const std::uint32_t crc = PpmFrameExporter::ComputeGoldenCrc32(px);
    if (!opt.dumpPpmPath.empty() &&
        !PpmFrameExporter::WritePpmFile(opt.dumpPpmPath, fb.width(), fb.height(), px,
                                        fb.stride_pixels())
             .is_ok())
    {
        (void)std::fprintf(stderr, "gbx_sim: failed to write PPM dump\n");
        return 1;
    }
    (void)std::printf("gbx_sim: OK (pixels=%zu, crc32=0x%08x, headless=%d)\n",
                      result.value().rendered_non_black_pixels, crc, opt.headless ? 1 : 0);
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    CliOptions opt{};
    bool exitEarly = false;
    if (!ParseArgs(argc, argv, opt, exitEarly) || exitEarly)
    {
        return exitEarly ? 0 : 2;
    }
    if (opt.smokeTest)
    {
        return RunSmokeMode(opt);
    }
    HostOsRuntime* os = CreateStaticHostOs();
    const HostOsConfig cfg{opt.stateDir, opt.sdDir, opt.skipOobe, opt.resetOobe};
    int rc = 0;
    if (opt.parityCheck)
    {
        rc = RunParityCheck(*os, cfg);
    }
    else
    {
        if (!os->Boot(cfg, 1000ULL))
        {
            (void)std::fprintf(stderr, "gbx_sim: HostOsRuntime boot FAILED\n");
            rc = 1;
        }
        else
        {
            const auto h = os->QueryHealth();
            (void)std::printf("gbx_sim: OS booted (flash=%d sd=%d daemons=%zu b18=%d oobe=%d)\n",
                              h.flashMounted ? 1 : 0, h.sdMounted ? 1 : 0, h.daemonsStarted,
                              h.all18Bound ? 1 : 0, h.oobeCompleted ? 1 : 0);
            if (!opt.dumpShellPpmPath.empty())
            {
                os->Render();
                if (!PpmFrameExporter::WritePpmFile(opt.dumpShellPpmPath, kWidth, kHeight,
                                                    os->FramebufferPixels(), kWidth)
                         .is_ok())
                {
                    (void)std::fprintf(stderr, "gbx_sim: failed to write shell PPM dump\n");
                    rc = 1;
                }
            }
            if (rc == 0 && !opt.headless)
            {
                rc = gbx::simulator::RunSdl2HostFrontend(*os, opt.scale);
            }
        }
    }
    os->~HostOsRuntime();
    return rc;
}
