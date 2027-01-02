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

#include <array>
#include <cstdint>

#include "TDeckLiveServices.hpp"
#include "TDeckShellPersistence.hpp"
#include "TDeckStorageClock.hpp"
#include "gbx/Api/Input/TouchGestureRecognizer.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Bootloader/BootControlBlock.hpp"
#include "gbx/Bootloader/BootTypes.hpp"
#include "gbx/Bootloader/Esp32S3/DisplaySt7789.hpp"
#include "gbx/Bootloader/Esp32S3/HardwareBringup.hpp"
#include "gbx/Bootloader/Esp32S3/InputTDeck.hpp"
#include "gbx/Bootloader/Esp32S3/PeripheralPowerEsp32S3.hpp"
#include "gbx/Bootloader/Esp32S3/RegistersPeripherals.hpp"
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

/// @brief Maps a raw I2C keyboard byte to `(PhysicalKeyCode, KeyModifiers)`.
[[nodiscard]] inline bool MapRawByteToPhysicalKey(bootloader::u8 raw,
                                                  api::input::PhysicalKeyCode& outKey,
                                                  api::input::KeyModifiers& outMods) noexcept
{
    using K = api::input::PhysicalKeyCode;
    using F = api::input::KeyModifierFlag;
    static constexpr std::array<K, 26U> kLetters{
        K::A, K::B, K::C, K::D, K::E, K::F, K::G, K::H, K::I, K::J, K::K, K::L, K::M,
        K::N, K::O, K::P, K::Q, K::R, K::S, K::T, K::U, K::V, K::W, K::X, K::Y, K::Z};
    outMods = {};
    if (raw >= 'a' && raw <= 'z')
    {
        outKey = kLetters[static_cast<std::size_t>(raw - 'a')];
        return true;
    }
    if (raw >= 'A' && raw <= 'Z')
    {
        outKey = kLetters[static_cast<std::size_t>(raw - 'A')];
        outMods.set(F::Shift);
        return true;
    }
    if (raw == ' ')
    {
        outKey = K::Space;
        return true;
    }
    if (raw == '$')
    {
        outKey = K::CurrencySpeaker;
        return true;
    }
    if (raw == 0x08U || raw == 0x7FU)
    {
        outKey = K::Backspace;
        return true;
    }
    if (raw == 0x03U || raw == 0x18U || raw == 0x16U)
    {
        outMods.set(F::Sym);
        outKey = (raw == 0x03U) ? K::C : ((raw == 0x18U) ? K::X : K::V);
        return true;
    }
    return false;
}

/// @brief Routes a single raw keyboard byte through `ImeRouter` into `DesktopShell`.
inline void RouteKeyboardByteThroughIme(bootloader::u8 raw, TDeckLiveServices& services,
                                        apps::desktop_shell::DesktopShell& shell,
                                        std::uint64_t nowMs) noexcept
{
    using apps::desktop_shell::ShellKey;
    using environment::input_method_service::ImeEditAction;
    services.KeyboardBacklight().OnKeyActivity(nowMs);
    if (raw == 0x0DU || raw == 0x0AU)
    {
        shell.HandleInput({ShellKey::Enter, '\0', true}, nowMs);
        return;
    }
    if (raw == 0x1BU)
    {
        shell.HandleInput({ShellKey::Back, '\0', true}, nowMs);
        return;
    }
    if (raw == 0x09U)
    {
        shell.HandleInput({ShellKey::Tab, '\t', true}, nowMs);
        return;
    }
    api::input::PhysicalKeyCode physKey = api::input::PhysicalKeyCode::None;
    api::input::KeyModifiers extMods{};
    if (!MapRawByteToPhysicalKey(raw, physKey, extMods))
    {
        if (raw >= 0x20U && raw < 0x7FU)
        {
            shell.HandleInput({ShellKey::Char, static_cast<char>(raw), true}, nowMs);
        }
        return;
    }
    auto& ime = services.Ime();
    const auto res = ime.ProcessKeyAt(physKey, true, nowMs, extMods);
    (void)ime.ProcessKeyAt(physKey, false, nowMs, extMods);
    if (res.m_editAction == ImeEditAction::Backspace ||
        res.m_editAction == ImeEditAction::DeleteForward)
    {
        shell.HandleInput({ShellKey::Backspace, '\0', true}, nowMs);
    }
    else if (res.m_editAction == ImeEditAction::Paste)
    {
        for (const char ch : services.Clipboard().Paste(nowMs))
        {
            shell.HandleInput({ShellKey::Char, ch, true}, nowMs);
        }
    }
    else if (res.m_emittedText)
    {
        for (const char ch : res.m_utf8.view())
        {
            shell.HandleInput({ShellKey::Char, ch, true}, nowMs);
        }
    }
    else if (res.m_layoutToggled)
    {
        shell.MarkDirty();
    }
}

/// @brief Pumps trackball, I2C keyboard (via `ImeRouter`), backlight, and GT911 touch into `shell`.
inline bool PumpShellInputs(bootloader::esp32s3::InputTDeck& input,
                            bootloader::esp32s3::TouchGt911& touch,
                            api::input::TouchGestureRecognizer& gesture,
                            TDeckLiveServices& services, apps::desktop_shell::DesktopShell& shell,
                            std::uint64_t nowMs) noexcept
{
    bool any = false;
    if (const bootloader::BootInputEvent ev = input.PollTrackball(); ev.pressed)
    {
        if (const auto key = MapBootInputKey(ev.key); key != apps::desktop_shell::ShellKey::None)
        {
            shell.HandleInput({key, '\0', true}, nowMs);
            any = true;
        }
    }
    bootloader::u8 raw = 0U;
    if (input.PollRawAscii(raw))
    {
        RouteKeyboardByteThroughIme(raw, services, shell, nowMs);
        any = true;
    }
    bootloader::esp32s3::TouchRawSample sample{};
    if (touch.Poll(input, static_cast<bootloader::u32>(nowMs), sample))
    {
        if (const auto g = gesture.Update({sample.touched, sample.x, sample.y, nowMs});
            g.kind != api::input::TouchGestureKind::None)
        {
            shell.HandleTouchGesture(g, nowMs);
        }
        any = true;
    }
    auto& kbdBl = services.KeyboardBacklight();
    kbdBl.OnScreenLocked(shell.IsLocked(), nowMs);
    kbdBl.Tick(nowMs);
    if (const std::uint8_t pwm = kbdBl.CurrentPwmLevel(); pwm != input.KeyboardBacklightLevel())
    {
        input.SetKeyboardBacklight(pwm);
    }
    return any;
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
                                   api::input::TouchGestureRecognizer& gesture,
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
        gesture.Reset();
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
