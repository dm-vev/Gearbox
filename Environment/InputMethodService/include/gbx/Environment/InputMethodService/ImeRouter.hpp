/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 3 — Operating System Environment (World1)
 * Module: GbxEnvironment (InputMethodService)
 * File:   ImeRouter.hpp
 *
 * Production hardware-keyboard IME router supporting EN QWERTY and selectable RU
 * (JCUKEN / Phonetic / Translit) layouts, Sym+Space live switching, 3-state
 * Shift/Alt/Sym sticky and locked layers, key auto-repeat timing, cursor editing
 * actions, and clipboard chord dispatch.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - Auto-repeat is strictly gated by `allows_key_repeat()` (never Enter/Confirm).
 */

#pragma once

#include <cstdint>
#include <string_view>

#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/KeyboardLayout.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Api/Input/Utf8LineEditor.hpp"
#include "gbx/Environment/InputMethodService/SystemClipboard.hpp"
#include "gbx/Foundation/StaticString.hpp"

namespace gbx::environment::input_method_service
{

/// @brief High-level editing command produced by `ImeRouter` for focused text fields.
enum class ImeEditAction : std::uint8_t
{
    None = 0U,
    InsertText = 1U,
    Backspace = 2U,
    DeleteForward = 3U,
    CursorLeft = 4U,
    CursorRight = 5U,
    CursorHome = 6U,
    CursorEnd = 7U,
    Copy = 8U,
    Cut = 9U,
    Paste = 10U,
    SelectAll = 11U,
    LayoutSwitched = 12U,
};

struct ImeRouteResult
{
    foundation::StaticString<7U> m_utf8{};
    char32_t m_codepoint{0U};
    api::input::KeyboardLayoutId m_activeLayout{api::input::KeyboardLayoutId::EnglishQwerty};
    api::input::KeyModifiers m_effectiveModifiers{};
    ImeEditAction m_editAction{ImeEditAction::None};
    bool m_layoutToggled{false};
    bool m_emittedText{false};
    bool m_symPending{false};
    bool m_isRepeat{false};
    bool m_extendSelection{false};
};

/// @brief Stateful hardware-keyboard IME translating physical keys into UTF-8 and edit commands.
class ImeRouter
{
public:
    static constexpr std::uint32_t kRepeatDelayMs = 350U;
    static constexpr std::uint32_t kRepeatIntervalMs = 85U;

    explicit ImeRouter(
        api::input::KeyboardLayoutId initialLayout = api::input::KeyboardLayoutId::EnglishQwerty,
        api::input::KeyboardLayoutId russianLayout =
            api::input::KeyboardLayoutId::RussianJcuken) noexcept;

    void Reset() noexcept;
    void SetLayout(api::input::KeyboardLayoutId layout) noexcept;
    void SetRussianLayout(api::input::KeyboardLayoutId russianLayout) noexcept;
    void CycleRussianLayout() noexcept;
    void ToggleLayout() noexcept;

    [[nodiscard]] api::input::KeyboardLayoutId ActiveLayout() const noexcept
    {
        return m_activeLayout;
    }
    [[nodiscard]] api::input::KeyboardLayoutId RussianLayout() const noexcept
    {
        return m_russianLayout;
    }
    [[nodiscard]] std::string_view LocaleBadge() const noexcept;
    [[nodiscard]] std::string_view ModifierBadge() const noexcept;
    [[nodiscard]] api::input::KeyModifiers EffectiveModifiers() const noexcept;
    [[nodiscard]] bool IsSymPending() const noexcept
    {
        return m_symHeld || m_symSticky != StickyMode::Off;
    }
    [[nodiscard]] bool IsShiftPending() const noexcept
    {
        return m_shiftLeftHeld || m_shiftRightHeld || m_shiftSticky != StickyMode::Off;
    }
    [[nodiscard]] bool IsAltPending() const noexcept
    {
        return m_altHeld || m_altSticky != StickyMode::Off;
    }
    [[nodiscard]] bool IsShiftLocked() const noexcept
    {
        return m_shiftSticky == StickyMode::Locked;
    }
    [[nodiscard]] bool IsAltLocked() const noexcept { return m_altSticky == StickyMode::Locked; }
    [[nodiscard]] bool IsSymLocked() const noexcept { return m_symSticky == StickyMode::Locked; }

    [[nodiscard]] ImeRouteResult ProcessKey(api::input::PhysicalKeyCode key, bool pressed,
                                            api::input::KeyModifiers externalMods = {}) noexcept;
    [[nodiscard]] ImeRouteResult ProcessKeyAt(api::input::PhysicalKeyCode key, bool pressed,
                                              std::uint64_t nowMs,
                                              api::input::KeyModifiers externalMods = {}) noexcept;
    [[nodiscard]] ImeRouteResult PollRepeat(std::uint64_t nowMs) noexcept;

    // The field address identifies focus only. Never dereference it between events.
    void ClearFocus() noexcept { m_field = nullptr; }
    bool ApplyToField(const ImeRouteResult& result, const char* field, char* data, std::size_t cap,
                      std::size_t& length, SystemClipboard& clipboard, std::uint64_t nowMs,
                      std::size_t* caret = nullptr) noexcept;

    static bool ApplyToEditor(const ImeRouteResult& result, api::input::Utf8LineEditor& editor,
                              SystemClipboard& clipboard, std::uint64_t nowMs) noexcept;

private:
    enum class StickyMode : std::uint8_t
    {
        Off = 0U,
        OneShot = 1U,
        Locked = 2U,
    };

    static StickyMode AdvanceSticky(StickyMode current) noexcept;
    void HandleModifierKey(api::input::PhysicalKeyCode key, bool pressed,
                           ImeRouteResult& out) noexcept;
    void MarkHeldModifiersUsed() noexcept;
    void ConsumeOneShotModifiers() noexcept;
    [[nodiscard]] ImeRouteResult TranslateActionKey(api::input::PhysicalKeyCode key,
                                                    api::input::KeyModifiers mods,
                                                    bool isRepeat) noexcept;
    [[nodiscard]] char32_t TranslateKey(api::input::PhysicalKeyCode key, bool shiftActive,
                                        bool symActive, bool altActive) const noexcept;
    static void EncodeUtf8(char32_t codepoint, ImeRouteResult& out) noexcept;

    api::input::KeyboardLayoutId m_activeLayout{api::input::KeyboardLayoutId::EnglishQwerty};
    api::input::KeyboardLayoutId m_russianLayout{api::input::KeyboardLayoutId::RussianJcuken};

    bool m_symHeld{false};
    bool m_altHeld{false};
    bool m_shiftLeftHeld{false};
    bool m_shiftRightHeld{false};
    bool m_symChordUsed{false};
    bool m_altChordUsed{false};
    bool m_shiftChordUsed{false};

    StickyMode m_symSticky{StickyMode::Off};
    StickyMode m_altSticky{StickyMode::Off};
    StickyMode m_shiftSticky{StickyMode::Off};

    api::input::PhysicalKeyCode m_repeatKey{api::input::PhysicalKeyCode::None};
    api::input::KeyModifiers m_repeatMods{};
    const char* m_field{nullptr};
    std::uint8_t m_length{};
    std::uint8_t m_anchor{};
    std::uint8_t m_caret{};
    std::uint64_t m_nextRepeatMs{0ULL};
};

} // namespace gbx::environment::input_method_service
