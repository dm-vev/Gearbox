// Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
// T-Deck Plus system image. Routes keyboard bytes through ImeRouter, handles
// trackball and touch events, and arbitrates SPI2 access for ST7789 GDMA blits.

#pragma once
#include "gbx/Applications/SecurityVault/VaultStore.hpp"
#include "gbx/Hardware/Controllers/Audio/Es7210Capture.hpp"

#include <array>
#include <cstdint>

#include "TDeckDisplayPump.hpp"
#include "TDeckLiveServices.hpp"
#include "TDeckPowerSupervisor.hpp"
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
inline api::power::WakeSource
PumpShellInputs(bootloader::esp32s3::InputTDeck& input, bootloader::esp32s3::TouchGt911& touch,
                api::input::TouchGestureRecognizer& gesture, TDeckLiveServices& services,
                apps::desktop_shell::DesktopShell& shell, std::uint64_t nowMs, bool screenOff,
                bool touchSleeping) noexcept
{
    using api::power::WakeSource;
    auto source = WakeSource::Unknown;
    // Drain synthetic releases together with their presses. Bound dispatch under a held key.
    for (unsigned i = 0; i < 8; ++i)
    {
        const auto ev = input.PollTrackball();
        if (ev.key == bootloader::BootInputKey::None)
        {
            break;
        }
        if (!ev.pressed)
        {
            continue;
        }
        if (const auto key = MapBootInputKey(ev.key); key != apps::desktop_shell::ShellKey::None)
        {
            shell.HandleInput({key, '\0', true}, nowMs);
            source = WakeSource::Trackball;
        }
    }
    bootloader::u8 raw = 0U;
    if (input.PollRawAscii(raw))
    {
        RouteKeyboardByteThroughIme(raw, services, shell, nowMs);
        source = WakeSource::PhysicalKeyboard;
    }
    bootloader::esp32s3::TouchRawSample sample{};
    if (!touchSleeping && touch.Poll(input, static_cast<bootloader::u32>(nowMs), sample))
    {
        if (const auto g = gesture.Update({sample.touched, sample.x, sample.y, nowMs});
            g.kind != api::input::TouchGestureKind::None)
        {
            shell.HandleTouchGesture(g, nowMs);
        }
        source = WakeSource::TouchPanel;
    }
    auto& kbdBl = services.KeyboardBacklight();
    kbdBl.OnScreenLocked(screenOff || shell.IsLocked(), nowMs);
    kbdBl.Tick(nowMs);
    if (const std::uint8_t pwm = kbdBl.CurrentPwmLevel(); pwm != input.KeyboardBacklightLevel())
    {
        input.SetKeyboardBacklight(pwm);
    }
    return source;
}

inline hardware::controllers::Es7210Capture
Microphone(bootloader::esp32s3::InputTDeck& bus) noexcept
{
    using Bus = bootloader::esp32s3::InputTDeck;
    using Adc = hardware::controllers::Es7210Capture;
    constexpr auto address = Adc::Reg::kDefaultI2cAddress7Bit;
    return {&bus, [](void* ctx, Adc::Byte reg, Adc::Byte& value) noexcept
            { return static_cast<Bus*>(ctx)->I2cWriteRead(address, &reg, 1, &value, 1); },
            [](void* ctx, Adc::Byte reg, Adc::Byte value) noexcept
            {
                const Adc::Byte pair[]{reg, value};
                return static_cast<Bus*>(ctx)->I2cWriteBytes(address, pair, 2);
            }};
}

/// Keep I2C available between sleep slices for the GPIO46 keyboard polling fallback.
inline bool ApplyDisplaySleepState(
    TDeckStorageClock& storage, const environment::power_profile_service::PowerTargetState& target,
    bootloader::esp32s3::DisplaySt7789& display,
    bootloader::esp32s3::PeripheralPowerEsp32S3& periph, bootloader::esp32s3::InputTDeck& input,
    api::input::TouchGestureRecognizer& gesture, apps::desktop_shell::DesktopShell& shell) noexcept
{
    const bool sleep = target.displaySleep;
    const bool transition = sleep != display.IsSleeping();
    input.SetI2cPollIntervalMs(target.inputPollIntervalMs);
    if (transition || (!sleep && display.IsIdle8Color() != target.displayIdle8Color))
    {
        if (!WithDisplayLease(storage.Arbiter(), storage.Spi2Slots().displaySlot,
                              [&]() noexcept
                              {
                                  if (sleep)
                                      display.EnterSleep();
                                  else
                                  {
                                      if (transition)
                                          display.ExitSleep(target.targetBacklightPercent);
                                      display.SetPanelIdleMode(target.displayIdle8Color);
                                  }
                                  return true;
                              }))
            return false;
        if (transition)
        {
            gesture.Reset();
            if (sleep)
                input.SetKeyboardBacklight(0U);
            else
                shell.MarkDirty();
        }
    }
    const bool parkTouch =
        target.tier == environment::power_profile_service::PowerTier::DeepStandby;
    if (periph.IsTouchSleeping() != parkTouch)
        periph.SetTouchSleep(parkTouch);
    if (!sleep && display.BacklightPercent() != target.targetBacklightPercent)
        display.SetBacklightPercent(target.targetBacklightPercent);
    return true;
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

/// True only on a physical user wake. Timer and radio wakes leave the panel dark.
inline bool SleepOrIdle(TDeckPowerSupervisor& power, TDeckKernelRuntime& kernel,
                        bootloader::esp32s3::InputTDeck& input,
                        const apps::desktop_shell::DesktopShell& shell,
                        const environment::power_profile_service::PowerTargetState& target,
                        std::uint64_t nowMs, bool touchAvailable) noexcept
{
    if (!target.displaySleep &&
        (shell.IsAnimating() || shell.NeedsContinuousTick() || shell.NeedsRender(nowMs)))
        return false;
    if (target.enterLightSleep && !power.IsSleepInhibited())
    {
        input.SetI2cSuspended(true);
        const auto wake = power.TryEnterLightSleep(target, &kernel, touchAvailable);
        input.SetI2cSuspended(false);
        if (wake)
            return power.LastWakeReport().should_illuminate_display();
    }
    auto& hw = bootloader::esp32s3::HardwareBringup::Instance();
    const auto budget =
        target.displaySleep && !power.IsSleepInhibited() ? target.inputPollIntervalMs : 2U;
    for (unsigned i = 0U; i < budget && !input.HasAnyTrackballActivity() &&
                          (!touchAvailable || hw.ReadGpio(bootloader::esp32s3::regs::kPinTouchIrq));
         ++i)
        hw.DelayUs(1000U);
    return false;
}
} // namespace gbx::system_image::detail
