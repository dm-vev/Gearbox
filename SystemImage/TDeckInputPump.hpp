/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckInputPump.hpp
 *
 * Routes hardware keyboard bytes through `ImeRouter` (RU/EN JCUKEN/Phonetic,
 * Sym+Space, Shift/Alt/Sym, SystemClipboard, KeyboardBacklightController),
 * pumps trackball/touch events, and arbitrates SPI2 TX-only ST7789 GDMA blits.
 */

#pragma once
#include "gbx/Applications/SecurityVault/VaultStore.hpp"

#include <algorithm>
#include <array>
#include <cstdint>

#include "TDeckKeyboardRouting.hpp"
#include "TDeckLiveServices.hpp"
#include "TDeckShellPersistence.hpp"
#include "TDeckStorageClock.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/Esp32S3/DisplaySt7789.hpp"
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"
#include "gbx/Bootloader/Esp32S3/PeripheralPowerEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersPeripherals.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersPower.hpp"
#include "gbx/Bootloader/Esp32S3/TouchGt911.hpp"

namespace gbx::system_image::detail
{

/// @brief Maps bootloader trackball/button key enum to `DesktopShell` key code.
[[nodiscard]] inline apps::desktop_shell::ShellKey
MapBootInputKey(bootloader::BootInputKey k) noexcept
{
    using apps::desktop_shell::ShellKey;
    constexpr std::array<ShellKey, 8> kMap{
        ShellKey::None,  ShellKey::Up,    ShellKey::Down,  ShellKey::Left,
        ShellKey::Right, ShellKey::Enter, ShellKey::Enter, ShellKey::Back,
    };
    const auto idx = static_cast<std::size_t>(k);
    return (idx < kMap.size()) ? kMap[idx] : ShellKey::None;
}

inline void RouteTrackball(bootloader::BootInputEvent ev, TDeckKeyboardState& keyboard,
                           TDeckLiveServices& services, apps::desktop_shell::DesktopShell& shell,
                           std::uint64_t nowMs) noexcept
{
    using Key = bootloader::BootInputKey;
    if (ev.key == Key::Click)
    {
        const bool confirm = !ev.pressed && keyboard.held && !keyboard.used;
        keyboard.held = ev.pressed;
        keyboard.used = false;
        if (!confirm)
            return;
    }
    else if (!ev.pressed)
        return;
    else if (ev.key == Key::Left || ev.key == Key::Right)
    {
        keyboard.used |= keyboard.held;
        RouteHorizontalStep(ev.key, services, shell, nowMs, keyboard.held);
        return;
    }
    keyboard.used |= keyboard.held;
    services.Ime().ClearFocus();
    shell.HandleInput({MapBootInputKey(ev.key), '\0', true}, nowMs);
}

inline void RouteTouchSample(const bootloader::esp32s3::TouchRawSample& sample,
                             apps::desktop_shell::DesktopShell& shell, std::uint64_t nowMs) noexcept
{
    using Phase = api::input::TouchPhase;
    const auto phase = sample.cancelled ? Phase::Cancelled
                       : sample.began   ? Phase::Began
                       : sample.touched ? Phase::Moved
                                        : Phase::Ended;
    // Preserve the initial zero-frame timestamp across release debounce and 32-bit wrap.
    const auto age = static_cast<std::uint32_t>(nowMs) - sample.timestampMs;
    const auto stamp =
        foundation::MonotonicTime{(nowMs - std::min<std::uint64_t>(age, nowMs)) * 1'000'000ULL};
    (void)shell.HandleTouch(api::input::TouchEvent::single(0U, phase, {sample.x, sample.y}, stamp));
}

inline bool PumpShellInputs(bootloader::esp32s3::InputTDeck& input,
                            bootloader::esp32s3::TouchGt911& touch, TDeckKeyboardState& keyboard,
                            TDeckLiveServices& services, apps::desktop_shell::DesktopShell& shell,
                            std::uint64_t nowMs) noexcept
{
    if (input.IsI2cSuspended())
    {
        const bool touchIrq = !bootloader::esp32s3::HardwareBringup::Instance().ReadGpio(
            bootloader::esp32s3::regs::kPinTouchIrq);
        const bool wake = keyboard.wakeOnly || input.HasAnyTrackballActivity() || touchIrq;
        if (wake)
        {
            keyboard = {};
            keyboard.wakeOnly = touchIrq;
            services.Ime().Reset();
        }
        return wake;
    }
    bool any = false;
    // Synthetic releases cost no render iterations. Bound the drain to keep I2C fair.
    for (unsigned i = 0; i < 8U; ++i)
    {
        const auto ev = input.PollTrackball();
        if (ev.key == bootloader::BootInputKey::None)
            break;
        RouteTrackball(ev, keyboard, services, shell, nowMs);
        any |= ev.pressed || ev.key == bootloader::BootInputKey::Click;
    }
    bootloader::u8 raw{};
    if (input.PollRawAscii(raw))
    {
        keyboard.used |= keyboard.held;
        RouteKeyboardByteThroughIme(raw, services, shell, nowMs, keyboard.held);
        any = true;
    }
    bootloader::esp32s3::TouchRawSample sample{};
    if (touch.Poll(input, static_cast<bootloader::u32>(nowMs), sample))
    {
        if (sample.began)
            services.Ime().ClearFocus();
        RouteTouchSample(sample, shell, nowMs);
        any |= !sample.cancelled;
    }
    return any;
}

inline void UpdateKeyboardLight(bootloader::esp32s3::InputTDeck& input, TDeckLiveServices& services,
                                const apps::desktop_shell::DesktopShell& shell, std::uint8_t limit,
                                std::uint64_t nowMs) noexcept
{
    auto& light = services.KeyboardBacklight();
    light.OnDaylightTheme(
        shell.ThemeMode() == api::user_interface::UiThemeMode::DaylightHighContrast, nowMs);
    light.OnScreenLocked(shell.IsLocked(), nowMs);
    input.SyncKeyboardBacklight(std::min(limit, light.CurrentPwmLevel()),
                                static_cast<bootloader::u32>(nowMs));
}

inline void IdleUntilInput(bootloader::esp32s3::InputTDeck& input,
                           bootloader::esp32s3::HardwareBringup& hw, bootloader::u32 raw) noexcept
{
    const auto budget = input.IsI2cSuspended() ? raw : std::min(raw, input.I2cPollIntervalMs());
    for (bootloader::u32 i = 0U; i < budget && !input.HasAnyTrackballActivity() &&
                                 hw.ReadGpio(bootloader::esp32s3::regs::kPinTouchIrq);
         ++i)
    {
        hw.DelayUs(1000U);
    }
}

inline void ApplyRadioPower(TDeckStorageClock& storage,
                            bootloader::esp32s3::PeripheralPowerEsp32S3& periph,
                            bootloader::esp32s3::LoraHardwarePowerMode mode) noexcept
{
    auto& bus = storage.Arbiter();
    if (const auto lease = bus.AcquireBus(storage.Spi2Slots().radioSlot); lease)
    {
        periph.ConfigureLoraPowerMode(mode);
        if (!bus.ReleaseBus(lease->ticketId).is_ok())
        {
            bootloader::esp32s3::HardwareBringup::Instance().LogLine(
                "[OS] SPI2 radio release failed");
        }
    }
}
template <typename Action>
[[nodiscard]] inline bool WithDisplayLease(TDeckStorageClock& storage, Action action) noexcept
{
    auto& bus = storage.Arbiter();
    const auto lease = bus.AcquireBus(storage.Spi2Slots().displaySlot);
    if (!lease)
    {
        return false;
    }
    const bool ok = action();
    return bus.ReleaseBus(lease->ticketId).is_ok() && ok;
}
/// @brief Coordinates display, GT911 touch, and I2C0 sleep/wake transitions.
inline void ApplyDisplaySleepState(TDeckStorageClock& storage, bool sleep,
                                   std::uint8_t backlightPct,
                                   bootloader::esp32s3::DisplaySt7789& display,
                                   bootloader::esp32s3::PeripheralPowerEsp32S3& periph,
                                   bootloader::esp32s3::InputTDeck& input,
                                   bootloader::esp32s3::TouchGt911& touch,
                                   TDeckKeyboardState& keyboard,
                                   apps::desktop_shell::DesktopShell& shell) noexcept
{
    if (sleep && !display.IsSleeping())
    {
        if (!WithDisplayLease(storage,
                              [&]()
                              {
                                  display.EnterSleep();
                                  return true;
                              }))
        {
            return;
        }
        if (input.KeyboardBacklightLevel() != 0U)
            input.SetKeyboardBacklight(0U);
        keyboard = {};
        touch.ResetContact();
        (void)shell.HandleTouch({});
        periph.SetTouchSleep(true);
        input.SetI2cSuspended(true);
    }
    else if (!sleep && display.IsSleeping())
    {
        if (!WithDisplayLease(storage,
                              [&]()
                              {
                                  display.ExitSleep(backlightPct);
                                  return true;
                              }))
        {
            return;
        }
        input.SetI2cSuspended(false);
        periph.SetTouchSleep(false);
        input.ResetTrackball();
        touch.ResetContact(keyboard.wakeOnly);
        keyboard = {};
        shell.MarkDirty();
    }
}
/// @brief Persists `mode` into the Boot Control Block and triggers a clean SoC reboot.
inline void RebootWithBcbMode(bootloader::BootMetadataStore& store,
                              bootloader::esp32s3::HardwareBringup& hw,
                              bootloader::BootRequestMode mode) noexcept
{
    bootloader::BootControlBlock bcb = bootloader::BootMetadataStore::DefaultControlBlock();
    (void)store.LoadControlBlock(bcb);
    bcb.request_mode = mode;
    if (!store.CommitControlBlock(bcb).is_ok())
    {
        hw.LogLine("[OS] Warning: reboot mode write failed");
    }
    hw.Reboot();
}
/// @brief Handles `DesktopShell` system actions (sleep, panic wipe, power off, reboot modes).
template <typename SleepFn>
inline void
DispatchShellSystemAction(apps::desktop_shell::SystemAction action, TDeckStorageClock& storageClock,
                          apps::desktop_shell::DesktopShellLiveContext& liveCtx,
                          bootloader::BootMetadataStore& store,
                          bootloader::esp32s3::HardwareBringup& hw, SleepFn&& enterSleep) noexcept
{
    using apps::desktop_shell::SystemAction;
    if (action == SystemAction::EnterSleep)
    {
        enterSleep();
        return;
    }
    if (action == SystemAction::PanicWipe)
    {
        if (liveCtx.vaultHooks && liveCtx.vaultHooks->scrubFile)
        {
            const auto& hooks = *liveCtx.vaultHooks;
            (void)hooks.scrubFile(hooks.userContext, apps::security_vault::VaultStore::kPath);
            (void)hooks.scrubFile(hooks.userContext, apps::security_vault::VaultStore::kLegacy);
        }
        WipeFlashSecrets(storageClock, liveCtx);
        (void)storageClock.SyncAllMounted();
        RebootWithBcbMode(store, hw, bootloader::BootRequestMode::Normal);
        return;
    }
    (void)storageClock.SyncAllMounted();
    if (action == SystemAction::PowerOff)
    {
        hw.PowerOff();
        return;
    }
    const auto mode =
        (action == SystemAction::RebootFastboot)
            ? bootloader::BootRequestMode::Fastboot
            : ((action == SystemAction::RebootRecovery) ? bootloader::BootRequestMode::Recovery
                                                        : bootloader::BootRequestMode::Normal);
    RebootWithBcbMode(store, hw, mode);
}
[[nodiscard]] inline bool ArbitratedDisplayBlitRect(TDeckStorageClock& storage,
                                                    bootloader::esp32s3::DisplaySt7789& display,
                                                    const bootloader::u16* pixels,
                                                    bootloader::esp32s3::DirtyRect rect) noexcept
{
    if (!rect.valid)
    {
        return false;
    }
    return WithDisplayLease(storage,
                            [&]()
                            {
                                return display.BlitRectClipped(pixels, rect) &&
                                       display.LastDmaDiagnostics().timeoutCount == 0U;
                            });
}
/// @brief Clips `dirty` to panel bounds and performs an arbitrated ST7789 GDMA blit.
[[nodiscard]] inline bool BlitShellDirtyRegion(TDeckStorageClock& storageClock,
                                               bootloader::esp32s3::DisplaySt7789& display,
                                               const bootloader::u16* pixels,
                                               const api::graphics::Rectangle& dirty) noexcept
{
    const auto rect = bootloader::esp32s3::DirtyRect::Clip(
        dirty.x, dirty.y, static_cast<bootloader::i32>(dirty.width),
        static_cast<bootloader::i32>(dirty.height), bootloader::kRecoveryDisplayWidth,
        bootloader::kRecoveryDisplayHeight);
    return ArbitratedDisplayBlitRect(storageClock, display, pixels, rect);
}
/// @brief Arbitrates full-frame ST7789 TX-only GDMA blit across the shared SPI2 bus.
[[nodiscard]] inline bool ArbitratedDisplayBlit(TDeckStorageClock& storageClock,
                                                bootloader::esp32s3::DisplaySt7789& display,
                                                const bootloader::u16* pixels) noexcept
{
    return ArbitratedDisplayBlitRect(
        storageClock, display, pixels,
        bootloader::esp32s3::DirtyRect{0U, 0U, bootloader::kRecoveryDisplayWidth - 1U,
                                       bootloader::kRecoveryDisplayHeight - 1U, true});
}
} // namespace gbx::system_image::detail
