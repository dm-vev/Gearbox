/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Operating System Environment (World1)
 * Module: GbxEnvironment (InputMethodService)
 * File:   ImeRouterActions.cpp
 *
 * Key translation, UTF-8 encoding, cursor navigation, and clipboard chord
 * execution for `ImeRouter`.
 */

#include "gbx/Environment/InputMethodService/ImeRouter.hpp"

#include "gbx/Foundation/Utf8.hpp"

namespace gbx::environment::input_method_service
{

ImeRouteResult ImeRouter::TranslateActionKey(api::input::PhysicalKeyCode key,
                                             api::input::KeyModifiers mods, bool isRepeat) noexcept
{
    using Key = api::input::PhysicalKeyCode;
    ImeRouteResult result{};
    result.m_activeLayout = m_activeLayout;
    result.m_isRepeat = isRepeat;
    result.m_extendSelection = mods.is_shift_active();

    if (key == Key::Space && mods.is_sym_active() && !mods.is_alt_active())
    {
        ToggleLayout();
        ConsumeOneShotModifiers();
        result.m_activeLayout = m_activeLayout;
        result.m_effectiveModifiers = EffectiveModifiers();
        result.m_layoutToggled = true;
        result.m_editAction = ImeEditAction::LayoutSwitched;
        return result;
    }

    if (mods.is_sym_active() && !mods.is_alt_active() && !isRepeat &&
        (key == Key::C || key == Key::X || key == Key::V || key == Key::A))
    {
        result.m_editAction =
            (key == Key::C)
                ? ImeEditAction::Copy
                : ((key == Key::X)
                       ? ImeEditAction::Cut
                       : ((key == Key::V) ? ImeEditAction::Paste : ImeEditAction::SelectAll));
        ConsumeOneShotModifiers();
        result.m_effectiveModifiers = EffectiveModifiers();
        result.m_symPending = IsSymPending();
        return result;
    }

    if (key == Key::Backspace)
    {
        result.m_editAction =
            mods.is_shift_active() ? ImeEditAction::DeleteForward : ImeEditAction::Backspace;
    }
    else if (key == Key::Delete)
    {
        result.m_editAction = ImeEditAction::DeleteForward;
    }
    else if (key == Key::Home || (key == Key::TrackballLeft && mods.is_alt_active()))
    {
        result.m_editAction = ImeEditAction::CursorHome;
    }
    else if (key == Key::TrackballRight && mods.is_alt_active())
    {
        result.m_editAction = ImeEditAction::CursorEnd;
    }
    else if (key == Key::TrackballLeft)
    {
        result.m_editAction = ImeEditAction::CursorLeft;
    }
    else if (key == Key::TrackballRight)
    {
        result.m_editAction = ImeEditAction::CursorRight;
    }
    else
    {
        const char32_t cp =
            TranslateKey(key, mods.is_shift_active(), mods.is_sym_active(), mods.is_alt_active());
        if (cp != 0U)
        {
            EncodeUtf8(cp, result);
            result.m_editAction = ImeEditAction::InsertText;
        }
    }

    if (!isRepeat)
    {
        ConsumeOneShotModifiers();
    }
    result.m_effectiveModifiers = EffectiveModifiers();
    result.m_symPending = IsSymPending();
    return result;
}

bool ImeRouter::ApplyToEditor(const ImeRouteResult& result, api::input::Utf8LineEditor& editor,
                              SystemClipboard& clipboard, std::uint64_t nowMs) noexcept
{
    switch (result.m_editAction)
    {
    case ImeEditAction::InsertText:
        return editor.InsertUtf8(result.m_utf8.view());
    case ImeEditAction::Backspace:
        return editor.Backspace();
    case ImeEditAction::DeleteForward:
        return editor.DeleteForward();
    case ImeEditAction::CursorLeft:
        return editor.MoveLeft(result.m_extendSelection);
    case ImeEditAction::CursorRight:
        return editor.MoveRight(result.m_extendSelection);
    case ImeEditAction::CursorHome:
        return editor.MoveHome(result.m_extendSelection);
    case ImeEditAction::CursorEnd:
        return editor.MoveEnd(result.m_extendSelection);
    case ImeEditAction::SelectAll:
        editor.SelectAll();
        return true;
    case ImeEditAction::Copy:
        return clipboard.Copy(editor.HasSelection() ? editor.SelectedText() : editor.Text(), nowMs);
    case ImeEditAction::Cut:
    {
        const std::string_view src = editor.HasSelection() ? editor.SelectedText() : editor.Text();
        if (!clipboard.Cut(src, nowMs))
        {
            return false;
        }
        return editor.HasSelection() ? editor.DeleteSelection() : (editor.Clear(), true);
    }
    case ImeEditAction::Paste:
        return editor.InsertUtf8(clipboard.Paste(nowMs));
    default:
        return false;
    }
}

char32_t ImeRouter::TranslateKey(api::input::PhysicalKeyCode key, bool shiftActive, bool symActive,
                                 bool altActive) const noexcept
{
    if (altActive)
    {
        const char32_t altChar = api::input::KeyboardLayout::map_alt_symbol(key);
        if (altChar != 0U)
        {
            return altChar;
        }
    }
    if (symActive && api::input::KeyboardLayout::is_russian(m_activeLayout))
    {
        const char32_t overflow =
            api::input::KeyboardLayout::map_sym_cyrillic_overflow(m_activeLayout, key, shiftActive);
        if (overflow != 0U)
        {
            return overflow;
        }
    }
    return api::input::KeyboardLayout::map_base_codepoint(m_activeLayout, key, shiftActive);
}

void ImeRouter::EncodeUtf8(char32_t codepoint, ImeRouteResult& out) noexcept
{
    char encoded[4]{};
    const std::uint8_t length = foundation::utf8::encode_one(codepoint, encoded);
    if (length > 0U)
    {
        (void)out.m_utf8.assign(std::string_view{encoded, length});
        out.m_codepoint = codepoint;
        out.m_emittedText = true;
    }
}

} // namespace gbx::environment::input_method_service
