/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — World1 Applications
 * Module: GbxApplications (DesktopShell)
 * File:   DesktopShellSecurity.cpp
 *
 * Lock Screen (PIN entry + exponential backoff + Panic PIN trigger hook +
 * Pocket-Guard input lock) and Long-Press Power Menu (Sleep / Lock / Reboot /
 * Recovery / Shutdown) integrated into DesktopShell.
 */

#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

#include <algorithm>
#include <array>
#include <atomic>

#include "gbx/Api/UserInterface/ClipboardBuffer.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell
{
namespace
{

using namespace api::graphics::e72;
using namespace api::user_interface::tree;

constexpr std::array<std::string_view, 12U> kPinKeys{
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "CLR", "0", "OK",
};
constexpr std::array<std::string_view, 5U> kPowerItemsEn{
    "Sleep", "Lock Screen", "Reboot", "Recovery", "Shutdown",
};
constexpr std::array<std::string_view, 5U> kPowerItemsRu{
    "Сон", "Блокировка", "Перезагрузка", "Recovery", "Выключить",
};

std::array<std::string_view, 5U> g_powerMenuLabels{};

void ScrubPinField(SecurePinBuffer& pin) noexcept
{
    pin.Scrub();
}

[[nodiscard]] bool ConstantTimePinEqual(std::string_view a, std::string_view b) noexcept
{
    const std::size_t maxLen = std::max(a.size(), b.size());
    std::uint8_t diff = static_cast<std::uint8_t>(a.size() ^ b.size());
    for (std::size_t i = 0U; i < maxLen; ++i)
    {
        const auto ca = (i < a.size()) ? static_cast<std::uint8_t>(a[i]) : 0U;
        const auto cb = (i < b.size()) ? static_cast<std::uint8_t>(b[i]) : 0U;
        diff = static_cast<std::uint8_t>(diff | static_cast<std::uint8_t>(ca ^ cb));
    }
    return diff == 0U;
}

} // namespace

void DesktopShell::LockScreen(std::uint64_t nowMs) noexcept
{
    m_modalKind = MenuModalKind::None;
    m_viewMode = ShellViewMode::LockScreen;
    ScrubPinField(m_security.m_lock.m_enteredPin);
    m_security.m_lock.m_keypadFocus = 0U;
    m_security.m_lock.m_lastErrorWrongPin = m_security.m_lock.m_pocketFirstKeySeen = false;
    m_security.m_lock.m_pocketGuardArmed = m_security.m_lock.m_pocketGuardEnabled;
    api::user_interface::ClipboardBuffer::scrub_zero();
    m_lastNowMs = nowMs;
    m_dirty = true;
    SyncStatusBar(nowMs);
}

void DesktopShell::OpenPowerMenu(std::uint64_t nowMs) noexcept
{
    m_modalKind = MenuModalKind::PowerMenu;
    m_security.m_powerCursor = 0U;
    m_animator.StartPopup(true, nowMs);
    m_lastNowMs = nowMs;
    m_dirty = true;
}

void DesktopShell::ConfigurePins(std::string_view unlockPin, std::string_view panicPin) noexcept
{
    if (unlockPin.size() >= 4U && unlockPin.size() <= 8U)
    {
        (void)m_security.m_lock.m_unlockPin.assign(unlockPin);
    }
    if (panicPin.size() >= 4U && panicPin.size() <= 8U && panicPin != unlockPin)
    {
        (void)m_security.m_lock.m_panicPin.assign(panicPin);
    }
    NotifySettingsChanged();
}

PinAttemptOutcome DesktopShell::SubmitLockPin(std::string_view pin, std::uint64_t nowMs) noexcept
{
    auto& lk = m_security.m_lock;
    if (lk.m_lockoutUntilMs > nowMs)
    {
        return PinAttemptOutcome::BackoffActive;
    }
    const bool hasPanic = !lk.m_panicPin.empty();
    const bool isPanic = hasPanic && ConstantTimePinEqual(pin, lk.m_panicPin.view());
    const bool isUnlock = ConstantTimePinEqual(pin, lk.m_unlockPin.view());
    if (isPanic)
    {
        ScrubPinField(lk.m_enteredPin);
        api::user_interface::ClipboardBuffer::scrub_zero();
        lk.m_panicTriggered = true;
        m_dirty = true;
        RequestSystemAction(SystemAction::PanicWipe);
        return PinAttemptOutcome::PanicTriggered;
    }
    if (isUnlock)
    {
        ScrubPinField(lk.m_enteredPin);
        lk.m_failedAttempts = 0U;
        lk.m_lockoutUntilMs = 0ULL;
        lk.m_lastErrorWrongPin = false;
        lk.m_pocketGuardArmed = false;
        m_viewMode = ShellViewMode::HomeGrid;
        m_dirty = true;
        return PinAttemptOutcome::Unlocked;
    }
    ScrubPinField(lk.m_enteredPin);
    if (lk.m_failedAttempts < 250U)
    {
        ++lk.m_failedAttempts;
    }
    lk.m_lastErrorWrongPin = true;
    const std::uint32_t delayMs = LockBackoffMsForAttempts(lk.m_failedAttempts);
    lk.m_lockoutUntilMs = (delayMs > 0U) ? (nowMs + delayMs) : 0ULL;
    m_dirty = true;
    return (delayMs > 0U) ? PinAttemptOutcome::BackoffActive : PinAttemptOutcome::WrongPin;
}

void DesktopShell::HandleLockScreenInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto& lk = m_security.m_lock;
    if (lk.m_pocketGuardArmed)
    {
        if (ev.key == ShellKey::Left)
        {
            lk.m_pocketFirstKeySeen = true;
        }
        else if ((ev.key == ShellKey::Right && lk.m_pocketFirstKeySeen) || ev.key == ShellKey::Menu)
        {
            lk.m_pocketGuardArmed = false;
            lk.m_pocketFirstKeySeen = false;
        }
        else
        {
            lk.m_pocketFirstKeySeen = false;
        }
        return;
    }

    if (lk.m_lockoutUntilMs > nowMs)
    {
        return;
    }
    if (ev.key == ShellKey::Menu)
    {
        (void)SubmitLockPin(lk.m_enteredPin.view(), nowMs);
        return;
    }
    if (ev.key == ShellKey::Char && ev.ascii >= '0' && ev.ascii <= '9')
    {
        lk.m_lastErrorWrongPin =
            lk.m_enteredPin.append_char(ev.ascii) ? false : lk.m_lastErrorWrongPin;
        return;
    }
    if (ev.key == ShellKey::Backspace || ev.key == ShellKey::Back)
    {
        if (lk.m_enteredPin.m_length > 0U)
        {
            volatile char* slot = &lk.m_enteredPin.m_bytes[--lk.m_enteredPin.m_length];
            *slot = '\0';
            std::atomic_signal_fence(std::memory_order_seq_cst);
        }
        return;
    }
    if (ev.key == ShellKey::Left || ev.key == ShellKey::Right || ev.key == ShellKey::Up ||
        ev.key == ShellKey::Down)
    {
        const std::int32_t d =
            (ev.key == ShellKey::Left)
                ? -1
                : ((ev.key == ShellKey::Right) ? 1 : ((ev.key == ShellKey::Up) ? -3 : 3));
        lk.m_keypadFocus = static_cast<std::uint8_t>((lk.m_keypadFocus + 12 + d) % 12);
        return;
    }
    if (ev.key == ShellKey::Enter)
    {
        if (lk.m_keypadFocus == 9U)
        {
            ScrubPinField(lk.m_enteredPin);
        }
        else if (lk.m_keypadFocus == 11U)
        {
            (void)SubmitLockPin(lk.m_enteredPin.view(), nowMs);
        }
        else
        {
            const char dig =
                (lk.m_keypadFocus == 10U) ? '0' : static_cast<char>('1' + lk.m_keypadFocus);
            lk.m_lastErrorWrongPin =
                lk.m_enteredPin.append_char(dig) ? false : lk.m_lastErrorWrongPin;
        }
    }
}

void DesktopShell::BuildLockScreenNodes(UiBuilder& b, NodeId body) const noexcept
{
    const auto& lk = m_security.m_lock;
    auto& tr = b.Tree();
    const NodeId top = b.AddNode(body, UiNodeKind::VStack, 58, UiSizeMode::Fixed);
    tr.Node(top).padX = 8, tr.Node(top).padY = 4;
    const NodeId title = b.AddNode(top, UiNodeKind::Label, 20, UiSizeMode::Fixed);
    tr.Node(title).font = E72FontFace::Row17, tr.Node(title).align = E72TextAlign::Center;
    b.SetTexts(title, lk.m_pocketGuardArmed
                          ? Tr("Pocket Guard Active", "Защита в кармане")
                          : Tr("Device Locked — Enter PIN", "Устройство заблокировано"));

    std::array<char, 40U> statusBuf{};
    foundation::BufferWriter sw{statusBuf};
    if (lk.m_pocketGuardArmed)
    {
        sw.write(Tr("Press Left+Right or Swipe Right", "Нажмите Влево+Вправо / Свайп"));
    }
    else if (lk.m_lockoutUntilMs > m_lastNowMs)
    {
        const std::uint64_t remSec = ((lk.m_lockoutUntilMs - m_lastNowMs) + 999ULL) / 1000ULL;
        sw.write(Tr("Locked out: ", "Подождите: ")).write_u64(remSec).write("s");
    }
    else if (lk.m_lastErrorWrongPin)
    {
        sw.write(Tr("Wrong PIN (", "Неверный PIN (")).write_u64(lk.m_failedAttempts).write(")");
    }
    else
    {
        for (std::size_t i = 0U; i < 6U; ++i)
        {
            sw.write((i < lk.m_enteredPin.size()) ? "* " : "_ ");
        }
    }
    const NodeId mask = b.AddNode(top, UiNodeKind::Label, 22, UiSizeMode::Fixed);
    tr.Node(mask).font = E72FontFace::Bold14;
    tr.Node(mask).align = E72TextAlign::Center;
    if (lk.m_lockoutUntilMs > m_lastNowMs || lk.m_lastErrorWrongPin)
    {
        tr.Node(mask).customColor = 0xF9A6U;
    }
    b.SetTexts(mask, sw.view());

    if (lk.m_pocketGuardArmed)
    {
        const NodeId bar = b.AddNode(body, UiNodeKind::ProgressBar, 38, UiSizeMode::Fixed);
        tr.Node(bar).flags |= kFlagExpanded;
        tr.Node(bar).i0 = lk.m_pocketFirstKeySeen ? 50 : 0;
        tr.Node(bar).i1 = 100;
        b.SetTexts(bar, Tr("Pocket Guard", "Защита"), Tr("Swipe / L+R", "Свайп / Л+П"));
        return;
    }

    for (std::size_t row = 0U; row < 4U; ++row)
    {
        const NodeId h = b.AddNode(body, UiNodeKind::HStack, 30, UiSizeMode::Fixed);
        tr.Node(h).padX = 24, tr.Node(h).gap = 6;
        for (std::size_t col = 0U; col < 3U; ++col)
        {
            const std::size_t idx = row * 3U + col;
            const NodeId cell = b.AddNode(h, UiNodeKind::ListRow, 28, UiSizeMode::Fixed);
            auto& cn = tr.Node(cell);
            cn.font = E72FontFace::Bold14, cn.i0 = 0, cn.i1 = 0,
            cn.i2 = static_cast<std::int32_t>(idx);
            cn.flags |= (idx == lk.m_keypadFocus) ? kFlagSelected : kFlagNone;
            b.SetTexts(cell, kPinKeys[idx]);
        }
    }
}

void DesktopShell::HandlePowerMenuInput(const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    constexpr std::size_t kCount = 5U;
    if (ev.key == ShellKey::Back)
    {
        m_modalKind = MenuModalKind::None;
        return;
    }
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
    {
        const std::size_t step = (ev.key == ShellKey::Up) ? (kCount - 1U) : 1U;
        m_security.m_powerCursor =
            static_cast<std::uint8_t>((m_security.m_powerCursor + step) % kCount);
        return;
    }
    if (ev.key != ShellKey::Enter)
    {
        return;
    }
    const auto pick = static_cast<PowerMenuItem>(m_security.m_powerCursor % kCount);
    m_modalKind = MenuModalKind::None;
    if (pick == PowerMenuItem::Sleep)
    {
        m_security.m_sleepRequested = true;
        RequestSystemAction(SystemAction::EnterSleep);
    }
    else if (pick == PowerMenuItem::Lock)
    {
        LockScreen(nowMs);
    }
    else if (pick == PowerMenuItem::Reboot)
    {
        m_security.m_rebootRequested = true;
        RequestSystemAction(SystemAction::RebootNormal);
    }
    else
    {
        RequestSystemAction(pick == PowerMenuItem::Recovery ? SystemAction::RebootRecovery
                                                            : SystemAction::PowerOff);
    }
}

void DesktopShell::BuildPowerMenuNodes(UiBuilder& b, NodeId screen) const noexcept
{
    const auto& src = IsRussian() ? kPowerItemsRu : kPowerItemsEn;
    for (std::size_t i = 0U; i < src.size(); ++i)
    {
        g_powerMenuLabels[i] = src[i];
    }
    const std::int32_t py = 74 + m_animator.PopupOffsetY();
    const NodeId pop =
        b.AddAbsolute(screen, UiNodeKind::PopupMenu, 70, static_cast<std::int16_t>(py), 180, 128);
    auto& pn = b.Tree().Node(pop);
    pn.alpha = m_animator.PopupAlpha();
    pn.i0 = static_cast<std::int32_t>(g_powerMenuLabels.size());
    pn.i1 = static_cast<std::int32_t>(m_security.m_powerCursor);
    pn.userData = g_powerMenuLabels.data();
}

} // namespace gbx::apps::desktop_shell
