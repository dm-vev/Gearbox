#include "gbx/Environment/InputMethodService/ImeRouter.hpp"

#include "gbx/Foundation/Utf8.hpp"

namespace gbx::environment::input_method_service
{

ImeRouter::ImeRouter(api::input::KeyboardLayoutId initialLayout) noexcept
    : m_activeLayout(initialLayout)
{
}

void ImeRouter::Reset() noexcept
{
    m_symHeld = false;
    m_shiftLeftHeld = false;
    m_shiftRightHeld = false;
    m_symSticky = false;
    m_shiftSticky = false;
}

void ImeRouter::SetLayout(api::input::KeyboardLayoutId layout) noexcept
{
    m_activeLayout = (layout == api::input::KeyboardLayoutId::EnglishQwerty)
                         ? api::input::KeyboardLayoutId::EnglishQwerty
                         : api::input::KeyboardLayoutId::RussianJcuken;
}

void ImeRouter::ToggleLayout() noexcept
{
    m_activeLayout = (m_activeLayout == api::input::KeyboardLayoutId::EnglishQwerty)
                         ? api::input::KeyboardLayoutId::RussianJcuken
                         : api::input::KeyboardLayoutId::EnglishQwerty;
}

std::string_view ImeRouter::LocaleBadge() const noexcept
{
    return api::input::KeyboardLayout::short_badge(m_activeLayout);
}

ImeRouteResult ImeRouter::ProcessKey(api::input::PhysicalKeyCode key, bool pressed,
                                     api::input::KeyModifiers externalMods) noexcept
{
    ImeRouteResult result{};
    result.m_activeLayout = m_activeLayout;

    if (key == api::input::PhysicalKeyCode::Sym)
    {
        m_symHeld = pressed;
        if (pressed)
        {
            m_symSticky = !m_symSticky;
        }
        result.m_symPending = m_symSticky || m_symHeld;
        return result;
    }

    if (key == api::input::PhysicalKeyCode::ShiftLeft ||
        key == api::input::PhysicalKeyCode::ShiftRight)
    {
        if (key == api::input::PhysicalKeyCode::ShiftLeft)
        {
            m_shiftLeftHeld = pressed;
        }
        else
        {
            m_shiftRightHeld = pressed;
        }
        if (pressed)
        {
            m_shiftSticky = !m_shiftSticky;
        }
        result.m_symPending = m_symSticky || m_symHeld;
        return result;
    }

    if (!pressed)
    {
        result.m_symPending = m_symSticky || m_symHeld;
        return result;
    }

    const bool symActive = m_symHeld || m_symSticky || externalMods.is_sym_active();
    const bool shiftActive =
        m_shiftLeftHeld || m_shiftRightHeld || m_shiftSticky || externalMods.is_shift_active();
    const bool altActive = externalMods.is_alt_active();

    if (key == api::input::PhysicalKeyCode::Space && symActive)
    {
        ToggleLayout();
        m_symSticky = false;
        result.m_activeLayout = m_activeLayout;
        result.m_layoutToggled = true;
        return result;
    }

    const char32_t cp = TranslateKey(key, shiftActive, symActive, altActive);
    if (symActive)
    {
        m_symSticky = false;
    }
    if (shiftActive)
    {
        m_shiftSticky = false;
    }

    if (cp != 0U)
    {
        EncodeUtf8(cp, result);
    }
    result.m_symPending = m_symSticky || m_symHeld;
    return result;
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
