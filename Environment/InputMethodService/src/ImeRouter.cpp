/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Operating System Environment (World1)
 * Module: GbxEnvironment (InputMethodService)
 * File:   ImeRouter.cpp
 *
 * Core modifier state machine (3-state sticky + lock + chord), layout selection,
 * and auto-repeat timing for `ImeRouter`.
 */

#include "gbx/Environment/InputMethodService/ImeRouter.hpp"

namespace gbx::environment::input_method_service
{

ImeRouter::ImeRouter(api::input::KeyboardLayoutId initialLayout,
                     api::input::KeyboardLayoutId russianLayout) noexcept
    : m_activeLayout(initialLayout)
    , m_russianLayout(api::input::KeyboardLayout::is_russian(russianLayout)
                          ? russianLayout
                          : api::input::KeyboardLayoutId::RussianJcuken)
{
    if (api::input::KeyboardLayout::is_russian(initialLayout))
    {
        m_russianLayout = initialLayout;
    }
}

void ImeRouter::Reset() noexcept
{
    ClearFocus();
    m_symHeld = false;
    m_altHeld = false;
    m_shiftLeftHeld = false;
    m_shiftRightHeld = false;
    m_symChordUsed = false;
    m_altChordUsed = false;
    m_shiftChordUsed = false;
    m_symSticky = StickyMode::Off;
    m_altSticky = StickyMode::Off;
    m_shiftSticky = StickyMode::Off;
    m_repeatKey = api::input::PhysicalKeyCode::None;
    m_repeatMods = {};
    m_nextRepeatMs = 0ULL;
}

void ImeRouter::SetLayout(api::input::KeyboardLayoutId layout) noexcept
{
    m_repeatKey = api::input::PhysicalKeyCode::None;
    m_activeLayout = layout;
    if (api::input::KeyboardLayout::is_russian(layout))
    {
        m_russianLayout = layout;
    }
}

void ImeRouter::SetRussianLayout(api::input::KeyboardLayoutId russianLayout) noexcept
{
    if (!api::input::KeyboardLayout::is_russian(russianLayout))
    {
        return;
    }
    m_repeatKey = api::input::PhysicalKeyCode::None;
    m_russianLayout = russianLayout;
    if (api::input::KeyboardLayout::is_russian(m_activeLayout))
    {
        m_activeLayout = russianLayout;
    }
}

void ImeRouter::CycleRussianLayout() noexcept
{
    const auto next = (m_russianLayout == api::input::KeyboardLayoutId::RussianJcuken)
                          ? api::input::KeyboardLayoutId::RussianPhonetic
                          : api::input::KeyboardLayoutId::RussianJcuken;
    SetRussianLayout(next);
}

void ImeRouter::ToggleLayout() noexcept
{
    m_repeatKey = api::input::PhysicalKeyCode::None;
    m_activeLayout = api::input::KeyboardLayout::is_russian(m_activeLayout)
                         ? api::input::KeyboardLayoutId::EnglishQwerty
                         : m_russianLayout;
}

std::string_view ImeRouter::LocaleBadge() const noexcept
{
    return api::input::KeyboardLayout::short_badge(m_activeLayout);
}

std::string_view ImeRouter::ModifierBadge() const noexcept
{
    return EffectiveModifiers().indicator_badge();
}

api::input::KeyModifiers ImeRouter::EffectiveModifiers() const noexcept
{
    api::input::KeyModifiers mods{};
    if (m_shiftLeftHeld || m_shiftRightHeld || m_shiftSticky == StickyMode::OneShot)
    {
        mods.set(api::input::KeyModifierFlag::Shift);
    }
    if (m_shiftSticky == StickyMode::Locked)
    {
        mods.set(api::input::KeyModifierFlag::ShiftLocked);
    }
    if (m_altHeld || m_altSticky == StickyMode::OneShot)
    {
        mods.set(api::input::KeyModifierFlag::Alt);
    }
    if (m_altSticky == StickyMode::Locked)
    {
        mods.set(api::input::KeyModifierFlag::AltLocked);
    }
    if (m_symHeld || m_symSticky == StickyMode::OneShot)
    {
        mods.set(api::input::KeyModifierFlag::Sym);
    }
    if (m_symSticky == StickyMode::Locked)
    {
        mods.set(api::input::KeyModifierFlag::SymLocked);
    }
    return mods;
}

ImeRouter::StickyMode ImeRouter::AdvanceSticky(StickyMode current) noexcept
{
    if (current == StickyMode::Off)
    {
        return StickyMode::OneShot;
    }
    return (current == StickyMode::OneShot) ? StickyMode::Locked : StickyMode::Off;
}

void ImeRouter::HandleModifierKey(api::input::PhysicalKeyCode key, bool pressed,
                                  ImeRouteResult& out) noexcept
{
    using Key = api::input::PhysicalKeyCode;
    if (key == Key::Sym)
    {
        if (pressed && !m_symHeld)
        {
            m_symHeld = true;
            m_symChordUsed = false;
        }
        else if (!pressed && m_symHeld)
        {
            m_symHeld = false;
            if (!m_symChordUsed)
            {
                m_symSticky = AdvanceSticky(m_symSticky);
            }
        }
    }
    else if (key == Key::Alt)
    {
        if (pressed && !m_altHeld)
        {
            m_altHeld = true;
            m_altChordUsed = false;
        }
        else if (!pressed && m_altHeld)
        {
            m_altHeld = false;
            if (!m_altChordUsed)
            {
                m_altSticky = AdvanceSticky(m_altSticky);
            }
        }
    }
    else if (key == Key::ShiftLeft || key == Key::ShiftRight)
    {
        const bool wasAnyHeld = m_shiftLeftHeld || m_shiftRightHeld;
        (key == Key::ShiftLeft) ? (m_shiftLeftHeld = pressed) : (m_shiftRightHeld = pressed);
        if (pressed && !wasAnyHeld)
        {
            m_shiftChordUsed = false;
        }
        else if (!pressed && wasAnyHeld && !m_shiftLeftHeld && !m_shiftRightHeld &&
                 !m_shiftChordUsed)
        {
            m_shiftSticky = AdvanceSticky(m_shiftSticky);
        }
    }
    out.m_effectiveModifiers = EffectiveModifiers();
    out.m_symPending = IsSymPending();
}

void ImeRouter::MarkHeldModifiersUsed() noexcept
{
    if (m_symHeld)
    {
        m_symChordUsed = true;
    }
    if (m_altHeld)
    {
        m_altChordUsed = true;
    }
    if (m_shiftLeftHeld || m_shiftRightHeld)
    {
        m_shiftChordUsed = true;
    }
}

void ImeRouter::ConsumeOneShotModifiers() noexcept
{
    if (m_symSticky == StickyMode::OneShot)
    {
        m_symSticky = StickyMode::Off;
    }
    if (m_altSticky == StickyMode::OneShot)
    {
        m_altSticky = StickyMode::Off;
    }
    if (m_shiftSticky == StickyMode::OneShot)
    {
        m_shiftSticky = StickyMode::Off;
    }
}

ImeRouteResult ImeRouter::ProcessKey(api::input::PhysicalKeyCode key, bool pressed,
                                     api::input::KeyModifiers externalMods) noexcept
{
    const auto result = ProcessKeyAt(key, pressed, 0ULL, externalMods);
    if (pressed)
    {
        m_repeatKey = api::input::PhysicalKeyCode::None;
    }
    return result;
}

ImeRouteResult ImeRouter::ProcessKeyAt(api::input::PhysicalKeyCode key, bool pressed,
                                       std::uint64_t nowMs,
                                       api::input::KeyModifiers externalMods) noexcept
{
    using Key = api::input::PhysicalKeyCode;
    ImeRouteResult result{};
    result.m_activeLayout = m_activeLayout;

    if (key == Key::Sym || key == Key::Alt || key == Key::ShiftLeft || key == Key::ShiftRight)
    {
        const auto before = EffectiveModifiers();
        HandleModifierKey(key, pressed, result);
        if (before != EffectiveModifiers())
        {
            m_repeatKey = Key::None;
        }
        return result;
    }
    if (!pressed)
    {
        if (m_repeatKey == key)
        {
            m_repeatKey = Key::None;
        }
        result.m_effectiveModifiers = EffectiveModifiers() | externalMods;
        result.m_symPending = IsSymPending();
        return result;
    }

    MarkHeldModifiersUsed();
    const api::input::KeyModifiers mods = EffectiveModifiers() | externalMods;
    if (api::input::allows_key_repeat(key) && !mods.is_sym_active() && !mods.is_ctrl_active() &&
        !mods.is_fn_active())
    {
        m_repeatKey = key;
        m_repeatMods = mods;
        m_nextRepeatMs = nowMs + kRepeatDelayMs;
    }
    else
    {
        m_repeatKey = Key::None;
    }
    return TranslateActionKey(key, mods, false);
}

ImeRouteResult ImeRouter::PollRepeat(std::uint64_t nowMs) noexcept
{
    ImeRouteResult result{};
    result.m_activeLayout = m_activeLayout;
    result.m_effectiveModifiers = EffectiveModifiers();
    result.m_symPending = IsSymPending();
    if (m_repeatKey == api::input::PhysicalKeyCode::None ||
        !api::input::allows_key_repeat(m_repeatKey) || nowMs < m_nextRepeatMs)
    {
        return result;
    }
    // Deliver at most one event per poll without accumulating scheduler jitter.
    m_nextRepeatMs += ((nowMs - m_nextRepeatMs) / kRepeatIntervalMs + 1ULL) * kRepeatIntervalMs;
    return TranslateActionKey(m_repeatKey, m_repeatMods, true);
}

} // namespace gbx::environment::input_method_service
