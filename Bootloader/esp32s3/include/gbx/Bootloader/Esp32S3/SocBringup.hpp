#pragma once

#include "gbx/Bootloader/BootTypes.hpp"

namespace gbx::bootloader::esp32s3
{

// Bare-metal ESP32-S3 SoC bringup: 240 MHz CPU PLL, Octal PSRAM probe, and APP_CPU Core 1 boot.
// Zero FreeRTOS / ESP-IDF OS dependencies. Provides deterministic host-mode state for tests.
class SocBringup
{
public:
    using Core1EntryFn = void (*)() noexcept;

    static constexpr u32 kTargetCpuFreqMhz = 240U;
    static constexpr u32 kDefaultPsramBytes = 8U * 1024U * 1024U;

    // Configures CPU PLL to 240 MHz and updates ROM frequency tracking on Xtensa.
    [[nodiscard]] static bool ConfigureCpuPll240Mhz() noexcept;

    // Probes active external Octal PSRAM size in bytes (mockable on Host).
    [[nodiscard]] static u32 ProbeExternalPsramBytes() noexcept;

    // Releases APP_CPU (Core 1) starting at entryPoint; rejects nullptr.
    [[nodiscard]] static bool BootAppCpuCore1(Core1EntryFn entryPoint) noexcept;

    // State inspection helpers (used by boot logging and host unit tests).
    [[nodiscard]] static u32 CpuFreqMhz() noexcept;
    [[nodiscard]] static bool PllConfigured() noexcept;
    [[nodiscard]] static bool IsCore1Booted() noexcept;
    [[nodiscard]] static Core1EntryFn Core1Entry() noexcept;

    // Host-only test controls (safe no-op effect on hardware register reads).
    static void SetHostMockPsramBytes(u32 bytes) noexcept;
    static void ResetHostState() noexcept;
};

} // namespace gbx::bootloader::esp32s3
