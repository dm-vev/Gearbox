#include <cstdio>
#include <span>
#include <string_view>

#include "gbx/Devices/HostSimulatorDevice/VirtualSdStorageDevice.hpp"
#include "gbx/Simulator/HostDirectoryBlockBackend.hpp"
#include "gbx/Simulator/HostSimulatorRunner.hpp"
#include "gbx/Simulator/PpmFrameExporter.hpp"

#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
#include <SDL2/SDL.h>
#endif

namespace
{

struct CliOptions
{
    gbx::simulator::HostSimulatorConfig simConfig{};
    std::string_view dumpPpmPath{};
    std::string_view sdDirectoryPath{};
};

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
        else if (arg == "--dump-ppm" || arg == "--sd-dir")
        {
            if ((i + 1) >= argc)
            {
                (void)std::fprintf(stderr, "gbx_sim: missing value for '%s'\n", argv[i]);
                return false;
            }
            const std::string_view value{argv[++i]};
            if (arg == "--dump-ppm")
            {
                outOptions.dumpPpmPath = value;
            }
            else
            {
                outOptions.sdDirectoryPath = value;
            }
        }
        else if (arg == "--help" || arg == "-h")
        {
            (void)std::printf(
                "Usage: gbx_sim [--headless] [--smoke-test] [--dump-ppm path] [--sd-dir path]\n");
            outExitEarly = true;
            return true;
        }
        else
        {
            (void)std::fprintf(stderr, "gbx_sim: unknown argument '%s'\n", argv[i]);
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
        (void)std::fprintf(stderr, "gbx_sim: failed to open virtual SD dir\n");
        return false;
    }
    sdDevice.AttachBackend(&backend);
    return sdDevice.initialize().is_ok() && sdDevice.is_media_present();
}

#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
void RunSdlEventLoop(SDL_Renderer* renderer, SDL_Texture* texture) noexcept
{
    bool running = true;
    while (running)
    {
        SDL_Event ev{};
        while (SDL_PollEvent(&ev) != 0)
        {
            if (ev.type == SDL_QUIT || (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE))
            {
                running = false;
            }
        }
        SDL_RenderClear(renderer);
        SDL_RenderCopy(renderer, texture, nullptr, nullptr);
        SDL_RenderPresent(renderer);
        SDL_Delay(16U);
    }
}

int PresentSdl2Window(const gbx::api::graphics::ConstPixelBuffer& fb, std::uint8_t scale) noexcept
{
    if (fb.empty() || SDL_Init(SDL_INIT_VIDEO) != 0)
    {
        return 1;
    }
    const int winW = static_cast<int>(fb.width()) * static_cast<int>(scale);
    const int winH = static_cast<int>(fb.height()) * static_cast<int>(scale);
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
                                static_cast<int>(fb.width()), static_cast<int>(fb.height()))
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

    SDL_UpdateTexture(texture, nullptr, fb.data(),
                      static_cast<int>(fb.stride_pixels() * sizeof(std::uint16_t)));
    RunSdlEventLoop(renderer, texture);
    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
#endif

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
        (void)std::fprintf(stderr, "gbx_sim: smoke pipeline FAILED\n");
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
        (void)std::fprintf(stderr, "gbx_sim: failed to write PPM dump\n");
        return 1;
    }

    const gbx::simulator::HostSimulatorReport& rep = result.value();
    (void)std::printf("gbx_sim: OK (pixels=%zu, crc32=0x%08x, sd_attached=%d, headless=%d)\n",
                      rep.rendered_non_black_pixels, frameCrc, sdDevice.is_media_present() ? 1 : 0,
                      options.simConfig.headless ? 1 : 0);

    if (options.simConfig.headless || options.simConfig.smoke_test)
    {
        return 0;
    }
#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
    return PresentSdl2Window(fb, options.simConfig.window_scale);
#else
    return 0;
#endif
}
