// Gearbox6 OS — cooked C3 bytes and focused editor dispatch.
#pragma once

#include "TDeckLiveServices.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Bootloader/BootPlatform.hpp"
#include <array>
#include <cstdint>

namespace gbx::system_image::detail
{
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
    if (raw == 0x01U)
    {
        outKey = K::A;
        outMods.set(F::Sym);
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

struct KeyboardEdit
{
    TDeckLiveServices& services;
    const environment::input_method_service::ImeRouteResult& result;
    std::uint64_t nowMs;
    bool handled{};

    static bool Apply(void* context, char* data, std::size_t cap, std::size_t& length,
                      const char* identity, std::size_t* caret) noexcept
    {
        auto& edit = *static_cast<KeyboardEdit*>(context);
        if (edit.handled)
            return false;
        edit.handled = true;
        return edit.services.Ime().ApplyToField(edit.result, identity, data, cap, length,
                                                edit.services.Clipboard(), edit.nowMs, caret);
    }
};

inline bool AllowsFieldEdit(const apps::desktop_shell::DesktopShell& shell) noexcept
{
    using namespace apps::desktop_shell;
    return !shell.IsLocked() && !shell.IsOobeActive() &&
           shell.ActiveModal() == MenuModalKind::None &&
           shell.CurrentApp() != ActiveAppId::SecurityVault;
}

inline void DispatchKeyboardEdit(TDeckLiveServices& services,
                                 apps::desktop_shell::DesktopShell& shell,
                                 const environment::input_method_service::ImeRouteResult& result,
                                 std::uint64_t nowMs, apps::desktop_shell::ShellKey key,
                                 char physical = '\0') noexcept
{
    using namespace apps::desktop_shell;
    KeyboardEdit edit{services, result, nowMs};
    ShellInputEvent event{key, physical, true};
    if (AllowsFieldEdit(shell))
        event.edit = {&edit, KeyboardEdit::Apply};
    if (event.edit.apply || key != ShellKey::Edit)
        shell.HandleInput(event, nowMs);
    if (!edit.handled)
        services.Ime().ClearFocus();
}

inline void PulseModifier(environment::input_method_service::ImeRouter& ime,
                          api::input::PhysicalKeyCode key) noexcept
{
    (void)ime.ProcessKey(key, true);
    (void)ime.ProcessKey(key, false);
}

// The stock keyboard emits characters with no key-up information. Never infer
// a held key from silence. The trackball button supplies a real chord prefix.
inline void RouteKeyboardByteThroughIme(bootloader::u8 raw, TDeckLiveServices& services,
                                        apps::desktop_shell::DesktopShell& shell,
                                        std::uint64_t nowMs, bool chord = false) noexcept
{
    using K = api::input::PhysicalKeyCode;
    using F = api::input::KeyModifierFlag;
    using A = environment::input_method_service::ImeEditAction;
    using apps::desktop_shell::ShellKey;
    auto& ime = services.Ime();
    services.KeyboardBacklight().OnKeyActivity(nowMs);
    if (chord && raw == '\t')
    {
        ime.CycleRussianLayout();
        ime.SetLayout(ime.RussianLayout());
        shell.SetInputLayout(true);
        return;
    }
    if (raw == '\r' || raw == '\n' || raw == 0x1BU || raw == '\t')
    {
        const auto key = raw == '\t'    ? ShellKey::Tab
                         : raw == 0x1BU ? ShellKey::Back
                                        : ShellKey::Enter;
        // Consume one-shots on control keys without inserting a newline.
        const auto control = key == ShellKey::Enter ? K::Enter
                             : key == ShellKey::Tab ? K::Tab
                                                    : K::Escape;
        (void)ime.ProcessKey(control, true);
        (void)ime.ProcessKey(control, false);
        ime.ClearFocus();
        shell.HandleInput({key, raw == '\t' ? '\t' : '\0', true}, nowMs);
        return;
    }
    K key{};
    api::input::KeyModifiers mods{};
    if (!MapRawByteToPhysicalKey(raw, key, mods))
    {
        if (raw >= 0x20U && raw < 0x7FU)
        {
            (void)ime.ProcessKey(K::None, true);
            environment::input_method_service::ImeRouteResult literal{};
            literal.m_editAction = A::InsertText;
            (void)literal.m_utf8.append_char(static_cast<char>(raw));
            DispatchKeyboardEdit(services, shell, literal, nowMs, ShellKey::Char,
                                 static_cast<char>(raw));
        }
        return;
    }
    // Button+S/L/B taps Shift/Alt/Sym. Repeating a tap locks, a third clears.
    if (chord && (key == K::S || key == K::L || key == K::B))
    {
        PulseModifier(ime, key == K::S ? K::ShiftLeft : key == K::L ? K::Alt : K::Sym);
        return;
    }
    if (chord)
        mods.set(key == K::Backspace ? F::Shift : F::Sym);
    const auto result = ime.ProcessKey(key, true, mods);
    (void)ime.ProcessKey(key, false, mods);
    if (result.m_layoutToggled)
    {
        shell.SetInputLayout(api::input::KeyboardLayout::is_russian(result.m_activeLayout));
        return;
    }
    if (result.m_editAction == A::InsertText)
    {
        // Preserve physical Latin shortcuts. Focused fields receive the complete UTF-8 edit.
        const auto ch = result.m_codepoint < 128U ? result.m_codepoint : raw;
        DispatchKeyboardEdit(services, shell, result, nowMs, ShellKey::Char, static_cast<char>(ch));
    }
    else if (result.m_editAction != A::None)
    {
        DispatchKeyboardEdit(services, shell, result, nowMs,
                             result.m_editAction == A::Backspace ? ShellKey::Backspace
                                                                 : ShellKey::Edit);
    }
}

struct TDeckKeyboardState
{
    bool held{};
    bool used{};
    bool wakeOnly{};
};

inline void RouteHorizontalStep(bootloader::BootInputKey direction, TDeckLiveServices& services,
                                apps::desktop_shell::DesktopShell& shell, std::uint64_t nowMs,
                                bool chord) noexcept
{
    using K = api::input::PhysicalKeyCode;
    using apps::desktop_shell::ShellKey;
    const bool left = direction == bootloader::BootInputKey::Left;
    const auto key = left ? K::TrackballLeft : K::TrackballRight;
    api::input::KeyModifiers mods{};
    if (chord)
        mods.set(api::input::KeyModifierFlag::Alt);
    const auto result = services.Ime().ProcessKey(key, true, mods);
    (void)services.Ime().ProcessKey(key, false, mods);
    DispatchKeyboardEdit(services, shell, result, nowMs, left ? ShellKey::Left : ShellKey::Right);
}
} // namespace gbx::system_image::detail
