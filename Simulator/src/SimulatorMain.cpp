#include <cstdio>
#include <cstring>
#include <string_view>

#include "gbx/Simulator/HostSimulatorRunner.hpp"

#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
#include <SDL2/SDL.h>
#endif

namespace {

#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
int present_sdl2_window(const gbx::api::graphics::ConstPixelBuffer& fb,
                        std::uint8_t scale) noexcept {
  if (fb.empty()) {
    return 1;
  }
  if (SDL_Init(SDL_INIT_VIDEO) != 0) {
    std::fprintf(stderr, "gbx_sim: SDL_Init failed: %s\n", SDL_GetError());
    return 1;
  }
  const int win_w = static_cast<int>(fb.width()) * static_cast<int>(scale);
  const int win_h = static_cast<int>(fb.height()) * static_cast<int>(scale);
  SDL_Window* window = SDL_CreateWindow("Gearbox6 OS Simulator (320x240 RGB565)",
                                        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, win_w,
                                        win_h, SDL_WINDOW_SHOWN);
  if (window == nullptr) {
    std::fprintf(stderr, "gbx_sim: SDL_CreateWindow failed: %s\n", SDL_GetError());
    SDL_Quit();
    return 1;
  }
  SDL_Renderer* renderer =
      SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
  if (renderer == nullptr) {
    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
  }
  SDL_Texture* texture =
      SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING,
                        static_cast<int>(fb.width()), static_cast<int>(fb.height()));
  if (renderer == nullptr || texture == nullptr) {
    if (texture != nullptr) {
      SDL_DestroyTexture(texture);
    }
    if (renderer != nullptr) {
      SDL_DestroyRenderer(renderer);
    }
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 1;
  }

  SDL_UpdateTexture(texture, nullptr, fb.data(),
                    static_cast<int>(fb.stride_pixels() * sizeof(std::uint16_t)));

  bool running = true;
  while (running) {
    SDL_Event ev{};
    while (SDL_PollEvent(&ev) != 0) {
      if (ev.type == SDL_QUIT ||
          (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE)) {
        running = false;
      }
    }
    SDL_RenderClear(renderer);
    SDL_RenderCopy(renderer, texture, nullptr, nullptr);
    SDL_RenderPresent(renderer);
    SDL_Delay(16U);
  }

  SDL_DestroyTexture(texture);
  SDL_DestroyRenderer(renderer);
  SDL_DestroyWindow(window);
  SDL_Quit();
  return 0;
}
#endif

}  // namespace

int main(int argc, char** argv) {
  gbx::simulator::HostSimulatorConfig config{};
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg{argv[i]};
    if (arg == "--headless") {
      config.headless = true;
    } else if (arg == "--smoke-test") {
      config.smoke_test = true;
    } else if (arg == "--help" || arg == "-h") {
      std::printf("Usage: gbx_sim [--headless] [--smoke-test]\n");
      return 0;
    } else {
      std::fprintf(stderr, "gbx_sim: unknown argument '%s'\n", argv[i]);
      return 2;
    }
  }

  gbx::simulator::HostSimulatorRunner runner{};
  const auto result = runner.run_smoke_pipeline();
  if (!result.has_value() || !result.value().all_passed()) {
    std::fprintf(stderr, "gbx_sim: smoke pipeline FAILED\n");
    return 1;
  }

  const gbx::simulator::HostSimulatorReport& rep = result.value();
  std::printf(
      "gbx_sim: OK (pixels=%zu, meshcore_airtime=%ums, meshtastic_airtime=%ums, "
      "protocol_switch=%ums, headless=%d)\n",
      rep.rendered_non_black_pixels, rep.meshcore_airtime_ms, rep.meshtastic_airtime_ms,
      rep.protocol_switch_ms, config.headless ? 1 : 0);

  if (config.headless || config.smoke_test) {
    return 0;
  }

#if defined(GEARBOX_HAVE_SDL2) && GEARBOX_HAVE_SDL2
  return present_sdl2_window(runner.front_framebuffer(), config.window_scale);
#else
  std::printf("gbx_sim: SDL2 disabled at build time; exiting cleanly.\n");
  return 0;
#endif
}
