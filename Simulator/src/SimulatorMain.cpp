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
 * `--headless --smoke-test`, `--mode`, `--bridge`, `--gps`, `--lora-udp-port`,
 * `--fastboot-port`, persistent `--state-dir` / `--sd-dir`, and PPM export.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <span>
#include <string_view>

#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Simulator/HostOsRuntime.hpp"
#include "gbx/Simulator/HostSimulatorRunner.hpp"
#include "gbx/Simulator/PpmFrameExporter.hpp"
#include "gbx/Simulator/SimulatorSdl2Frontend.hpp"

namespace
{

using gbx::apps::desktop_shell::DesktopShell;
using gbx::simulator::HostBootMode;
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
    bool gpsEnabled{true};
    double gpsLatDeg{55.7558};
    double gpsLonDeg{37.6173};
    std::uint16_t loraUdpPort{4403U};
    std::uint16_t fastbootTcpPort{5554U};
    HostBootMode initialMode{HostBootMode::NormalOs};
    std::uint8_t scale{3U};
    std::string_view dumpPpmPath{};
    std::string_view dumpShellPpmPath{};
    std::string_view stateDir{".gbx_host_state"};
    std::string_view sdDir{};
    std::string_view sdImportDir{};
    std::string_view bridgeEndpoint{};
    std::string_view bridgeToken{};
    std::string_view bridgeSpkiPin{};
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
        "  --sd-import <dir>       Import host directory files into /sd/\n"
        "  --scale <1..6>          SDL2 window integer scale (default 3 -> 960x720)\n"
        "  --mode <name>           Initial mode: normal | recovery | fastboot\n"
        "  --bridge <host:port>    CompanionBridge TCP endpoint override\n"
        "  --bridge-token <tok>    CompanionBridge bearer auth token\n"
        "  --bridge-spki <b64>     CompanionBridge SPKI SHA-256 pin override\n"
        "  --gps <lat>,<lon>       Override simulated GNSS coordinates (default 55.7558,37.6173)\n"
        "  --no-gps                Start with simulated GNSS disabled (toggle live via F6)\n"
        "  --lora-udp-port <port>  UDP multicast LoRa port (default 4403, 0 disables)\n"
        "  --fastboot-port <port>  Localhost Fastboot TCP port (default 5554, 0 disables)\n"
        "  --skip-oobe             Mark Setup Wizard done and jump to Home\n"
        "  --reset-oobe            Reset Setup Wizard flag and launch OOBE\n"
        "  --parity-check          Run automated full-parity host OS verification\n"
        "  --headless              Skip SDL2 window\n"
        "  --smoke-test            Run lightweight HostSimulatorRunner smoke pipeline\n"
        "  --dump-ppm <path>       Write smoke framebuffer PPM\n"
        "  --dump-shell-ppm <path> Write full-parity framebuffer PPM\n");
}

bool ParseU16(std::string_view text, std::uint16_t& outVal) noexcept
{
    std::uint32_t v = 0U;
    if (text.empty() || text.size() > 5U)
    {
        return false;
    }
    for (const char c : text)
    {
        if (c < '0' || c > '9')
        {
            return false;
        }
        v = (v * 10U) + static_cast<std::uint32_t>(c - '0');
    }
    if (v > 65535U)
    {
        return false;
    }
    outVal = static_cast<std::uint16_t>(v);
    return true;
}

bool ParseGpsPair(std::string_view text, double& outLat, double& outLon) noexcept
{
    const std::size_t comma = text.find(',');
    if (comma == std::string_view::npos)
    {
        return false;
    }
    std::array<char, 32U> a{};
    std::array<char, 32U> b{};
    const auto s1 = text.substr(0U, comma);
    const auto s2 = text.substr(comma + 1U);
    if (s1.empty() || s2.empty() || s1.size() >= a.size() || s2.size() >= b.size())
    {
        return false;
    }
    s1.copy(a.data(), s1.size());
    s2.copy(b.data(), s2.size());
    char* endA = nullptr;
    char* endB = nullptr;
    outLat = std::strtod(a.data(), &endA);
    outLon = std::strtod(b.data(), &endB);
    return (*endA == '\0') && (*endB == '\0') && outLat >= -90.0 && outLat <= 90.0 &&
           outLon >= -180.0 && outLon <= 180.0;
}

bool ParseMode(std::string_view text, HostBootMode& outMode) noexcept
{
    if (text == "normal")
        return (outMode = HostBootMode::NormalOs), true;
    if (text == "recovery")
        return (outMode = HostBootMode::Recovery), true;
    if (text == "fastboot")
        return (outMode = HostBootMode::Fastboot), true;
    return false;
}

bool ParseValueOption(std::string_view arg, std::string_view val, CliOptions& out) noexcept
{
    if (arg == "--scale")
    {
        if (val.size() != 1U || val[0U] < '1' || val[0U] > '6')
        {
            return false;
        }
        out.scale = static_cast<std::uint8_t>(val[0U] - '0');
        return true;
    }
    if (arg == "--mode")
    {
        return ParseMode(val, out.initialMode);
    }
    if (arg == "--gps")
    {
        return ParseGpsPair(val, out.gpsLatDeg, out.gpsLonDeg);
    }
    if (arg == "--lora-udp-port")
    {
        return ParseU16(val, out.loraUdpPort);
    }
    if (arg == "--fastboot-port")
    {
        return ParseU16(val, out.fastbootTcpPort);
    }
    if (arg == "--bridge")
        out.bridgeEndpoint = val;
    else if (arg == "--bridge-token")
        out.bridgeToken = val;
    else if (arg == "--bridge-spki")
        out.bridgeSpkiPin = val;
    else if (arg == "--sd-import")
        out.sdImportDir = val;
    else if (arg == "--dump-ppm")
        out.dumpPpmPath = val;
    else if (arg == "--dump-shell-ppm")
        out.dumpShellPpmPath = val;
    else if (arg == "--state-dir")
        out.stateDir = val;
    else
        out.sdDir = val;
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
        else if (arg == "--no-gps")
        {
            out.gpsEnabled = false;
        }
        else if (arg == "--help" || arg == "-h")
        {
            PrintUsage();
            return exitEarly = true;
        }
        else if (arg == "--dump-ppm" || arg == "--dump-shell-ppm" || arg == "--sd-dir" ||
                 arg == "--sd-import" || arg == "--state-dir" || arg == "--scale" ||
                 arg == "--mode" || arg == "--gps" || arg == "--bridge" ||
                 arg == "--bridge-token" || arg == "--bridge-spki" || arg == "--lora-udp-port" ||
                 arg == "--fastboot-port")
        {
            if ((i + 1) >= argc || !ParseValueOption(arg, argv[++i], out))
            {
                (void)std::fprintf(stderr, "gbx_sim: invalid or missing value for '%s'\n", argv[i]);
                return false;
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
    const HostOsConfig cfg{opt.stateDir,        opt.sdDir,       opt.sdImportDir,
                           opt.bridgeEndpoint,  opt.bridgeToken, opt.bridgeSpkiPin,
                           opt.skipOobe,        opt.resetOobe,   opt.gpsEnabled,
                           opt.gpsLatDeg,       opt.gpsLonDeg,   opt.loraUdpPort,
                           opt.fastbootTcpPort, opt.initialMode};
    int rc = 0;
    if (opt.parityCheck)
    {
        rc = gbx::simulator::RunHostParityCheck(*os, cfg);
    }
    else if (!os->Boot(cfg, 1000ULL))
    {
        (void)std::fprintf(stderr, "gbx_sim: HostOsRuntime boot FAILED\n");
        rc = 1;
    }
    else
    {
        const auto h = os->QueryHealth();
        (void)std::printf("gbx_sim: OS booted (flash=%d sd=%d daemons=%zu b18=%d oobe=%d audio=%d "
                          "tcp=%d lora=%d)\n",
                          h.flashMounted ? 1 : 0, h.sdMounted ? 1 : 0, h.daemonsStarted,
                          h.all18Bound ? 1 : 0, h.oobeCompleted ? 1 : 0,
                          h.audioSinkAttached ? 1 : 0, h.bridgeTransportAttached ? 1 : 0,
                          h.loraUdpOpen ? 1 : 0);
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
        if (rc == 0 && opt.headless && !opt.bridgeEndpoint.empty())
        {
            rc = gbx::simulator::RunHeadlessBridgeSync(*os);
        }
        else if (rc == 0 && !opt.headless)
        {
            rc = gbx::simulator::RunSdl2HostFrontend(*os, opt.scale);
        }
    }
    os->~HostOsRuntime();
    return rc;
}
