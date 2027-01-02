/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckPsramWorkspace.hpp
 *
 * Exact 1.0 MiB linear OPI PSRAM system workspace carve-out at `0x3C800000`
 * (reclaiming ~240 KiB of internal `.dram0.bss` by relocating the framebuffer,
 * wallpaper cache, and DesktopShell instance out of internal SRAM).
 *
 * Invariants:
 *   - ZERO PSRAM access prior to `SocBringup::ConfigureExtMemCaches()`.
 *   - Never emit a `0x3C800000` `PT_LOAD` segment or global constructor in PSRAM.
 *   - `PsramPoolManager` starts strictly at `0x3C900000` (7.0 MiB), zero overlap.
 *   - Host builds use a static fallback array initialized only inside
 *     `InitSystemPsramWorkspace()`.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

#include "gbx/Api/UserInterface/UiFastRender.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

namespace gbx::system_image
{

/// @brief Base address of the 1.0 MiB system PSRAM workspace (MMU pages 128..143).
inline constexpr std::uintptr_t kSystemPsramBase = 0x3C800000U;
/// @brief Exact size of the system PSRAM workspace carve-out (16 x 64 KiB pages).
inline constexpr std::size_t kSystemPsramBytes = 1024U * 1024U;

/// @brief Base address of the 7.0 MiB app arena PSRAM window (MMU pages 144..255).
inline constexpr std::uintptr_t kAppPsramBase = 0x3C900000U;
/// @brief Exact size of the app arena PSRAM window (112 x 64 KiB pages).
inline constexpr std::size_t kAppPsramBytes = 7U * 1024U * 1024U;

/// The binding table must outlive the shell that references it.
struct ShellWorkspace
{
    apps::desktop_shell::DesktopShellLiveContext live{};
    apps::desktop_shell::DesktopShell shell{};
};

/// @brief Exact byte layout of the 1.0 MiB OPI PSRAM system workspace at `0x3C800000`.
///
/// Every sub-region is strictly non-overlapping and aligned for 32-byte cache lines or
/// placement-new object alignment. None of these buffers may be passed directly to
/// `esp_rom_spiflash_read/write` (which suspends DCache) or directly to GDMA engines.
struct alignas(32) SystemPsramWorkspace
{
    static constexpr std::size_t kFramebufferBytes = 156U * 1024U;
    static constexpr std::size_t kWallpaperBytes = 156U * 1024U;
    static constexpr std::size_t kShellStorageBytes = 88U * 1024U;
    static constexpr std::size_t kWifiNetScratchBytes = 128U * 1024U;
    static constexpr std::size_t kLoaderSnapshotBytes = 256U * 1024U;
    // Loader workspace holds kernel arenas and board metadata, mesh and service records,
    // then 128 KiB of package staging. Offsets are relative to loaderSnapshotScratch.
    static constexpr std::size_t kMeshOffset = 64U * 1024U;
    static constexpr std::size_t kLoaderTailOffset = 128U * 1024U;
    static constexpr std::size_t kMapTileCacheBytes = 64U * 1024U;
    static constexpr std::size_t kAudioStreamBytes = 64U * 1024U;
    static constexpr std::size_t kReservedMarginBytes = 112U * 1024U;

    /// +0x000000 (156 KiB): 320x240 RGB565 primary display framebuffer (CPU-cached).
    alignas(32) std::array<std::uint8_t, kFramebufferBytes> framebuffer;
    /// +0x027000 (156 KiB): Cached wallpaper bitmap attached to `WallpaperCache`.
    alignas(32) std::array<std::uint8_t, kWallpaperBytes> wallpaperBuf;
    /// +0x04E000 (88 KiB): Placement-new storage for the shell and its live context.
    alignas(16) std::array<std::uint8_t, kShellStorageBytes> shellStorage;
    /// +0x064000 (128 KiB): Wi-Fi control pool, TCP windows, TLS 1.3 & CBOR scratch.
    alignas(32) std::array<std::uint8_t, kWifiNetScratchBytes> wifiNetScratch;
    /// +0x084000 (256 KiB): `.gbx` loader staging and PSRAM OOM snapshot scratch.
    alignas(32) std::array<std::uint8_t, kLoaderSnapshotBytes> loaderSnapshotScratch;
    /// +0x0C4000 (64 KiB): Offline OSM `.gbt` tile LRU cache.
    alignas(32) std::array<std::uint8_t, kMapTileCacheBytes> mapTileCache;
    /// +0x0D4000 (64 KiB): Audio WAV/FLAC/MP3 decoded stream staging buffer.
    alignas(32) std::array<std::uint8_t, kAudioStreamBytes> audioStreamScratch;
    /// +0x0E4000 (112 KiB): Reserved system PSRAM expansion margin.
    alignas(32) std::array<std::uint8_t, kReservedMarginBytes> reservedMargin;

    /// @brief Returns a typed mutable span over the 320x240 RGB565 framebuffer pixels.
    [[nodiscard]] std::span<std::uint16_t> FramebufferPixels() noexcept
    {
        return std::span<std::uint16_t>{reinterpret_cast<std::uint16_t*>(framebuffer.data()),
                                        apps::desktop_shell::DesktopShell::kFramebufferPixels};
    }

    /// @brief Returns a typed mutable span over the 320x240 RGB565 wallpaper buffer pixels.
    [[nodiscard]] std::span<std::uint16_t> WallpaperPixels() noexcept
    {
        return std::span<std::uint16_t>{reinterpret_cast<std::uint16_t*>(wallpaperBuf.data()),
                                        apps::desktop_shell::DesktopShell::kFramebufferPixels};
    }
};

static_assert(sizeof(SystemPsramWorkspace) == kSystemPsramBytes,
              "SystemPsramWorkspace must occupy exactly 1.0 MiB");
static_assert(offsetof(SystemPsramWorkspace, framebuffer) == 0x000000U);
static_assert(offsetof(SystemPsramWorkspace, wallpaperBuf) == 0x027000U);
static_assert(offsetof(SystemPsramWorkspace, shellStorage) == 0x04E000U);
static_assert(offsetof(SystemPsramWorkspace, wifiNetScratch) == 0x064000U);
static_assert(offsetof(SystemPsramWorkspace, loaderSnapshotScratch) == 0x084000U);
static_assert(offsetof(SystemPsramWorkspace, mapTileCache) == 0x0C4000U);
static_assert(offsetof(SystemPsramWorkspace, audioStreamScratch) == 0x0D4000U);
static_assert(offsetof(SystemPsramWorkspace, reservedMargin) == 0x0E4000U);
static_assert(sizeof(ShellWorkspace) <= SystemPsramWorkspace::kShellStorageBytes,
              "Shell and live context exceed the reserved PSRAM shellStorage slot");
static_assert(alignof(ShellWorkspace) <= alignof(SystemPsramWorkspace));
static_assert(offsetof(SystemPsramWorkspace, shellStorage) % alignof(ShellWorkspace) == 0U);
static_assert(apps::desktop_shell::DesktopShell::kFramebufferPixels * sizeof(std::uint16_t) <=
                  SystemPsramWorkspace::kFramebufferBytes,
              "RGB565 framebuffer exceeds reserved PSRAM framebuffer slot");
static_assert((kSystemPsramBase + sizeof(SystemPsramWorkspace)) == kAppPsramBase,
              "System PSRAM workspace must end exactly where app PSRAM pool starts");
static_assert((kAppPsramBase + kAppPsramBytes) == 0x3D000000U,
              "App PSRAM pool must end exactly at top of 8 MiB linear window");

namespace detail
{

/// @brief Resolves the raw system workspace address without touching memory before MMU setup.
[[nodiscard]] inline SystemPsramWorkspace* ResolveSystemPsramWorkspace() noexcept
{
#if defined(__XTENSA__)
    return reinterpret_cast<SystemPsramWorkspace*>(kSystemPsramBase);
#else
    alignas(32) static std::array<std::uint8_t, sizeof(SystemPsramWorkspace)> s_hostWorkspace;
    return reinterpret_cast<SystemPsramWorkspace*>(s_hostWorkspace.data());
#endif
}

} // namespace detail

/// @brief Zero-initializes the 1.0 MiB system PSRAM workspace and attaches `WallpaperCache`.
///
/// MUST be called strictly AFTER `SocBringup::ConfigureCpuPll240Mhz()` and
/// `SocBringup::ConfigureExtMemCaches()` have mapped EXTMEM MMU entries `128..255`.
///
/// @return Non-null pointer to the zeroed `SystemPsramWorkspace`.
[[nodiscard]] inline SystemPsramWorkspace* InitSystemPsramWorkspace() noexcept
{
    SystemPsramWorkspace* ws = detail::ResolveSystemPsramWorkspace();
    std::memset(ws, 0, sizeof(SystemPsramWorkspace));
    api::user_interface::tree::WallpaperCache::Instance().AttachExternalBuffer(
        ws->WallpaperPixels());
    return ws;
}

/// @brief Verifies that `ptr` lies inside the non-overlapping 1.0 MiB system PSRAM carve-out.
[[nodiscard]] inline bool IsAddressInSystemPsram(const void* ptr) noexcept
{
#if defined(__XTENSA__)
    const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
    return addr >= kSystemPsramBase && addr < kAppPsramBase;
#else
    const auto addr = reinterpret_cast<std::uintptr_t>(ptr);
    const auto base = reinterpret_cast<std::uintptr_t>(detail::ResolveSystemPsramWorkspace());
    return addr >= base && addr < (base + sizeof(SystemPsramWorkspace));
#endif
}

} // namespace gbx::system_image
