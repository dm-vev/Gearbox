#pragma once

#include <cstdint>
#include <string_view>

#include "gbx/Api/Input/KeyModifiers.hpp"
#include "gbx/Api/Input/KeyboardLayout.hpp"
#include "gbx/Api/Input/PhysicalKeyCode.hpp"
#include "gbx/Foundation/StaticString.hpp"

namespace gbx::environment::input_method_service
{

struct ImeRouteResult
{
    foundation::StaticString<7U> m_utf8{};
    char32_t m_codepoint{0U};
    api::input::KeyboardLayoutId m_activeLayout{api::input::KeyboardLayoutId::EnglishQwerty};
    bool m_layoutToggled{false};
    bool m_emittedText{false};
    bool m_symPending{false};
};

// Routes physical T-Deck keys into EN QWERTY / RU JCUKEN UTF-8 text via KeyboardLayout
// and gbx::foundation::utf8, toggling EN <-> RU on Sym+Space (chord or sequential).
class ImeRouter
{
public:
    explicit ImeRouter(api::input::KeyboardLayoutId initialLayout =
                           api::input::KeyboardLayoutId::EnglishQwerty) noexcept;

    void Reset() noexcept;
    void SetLayout(api::input::KeyboardLayoutId layout) noexcept;
    void ToggleLayout() noexcept;

    [[nodiscard]] api::input::KeyboardLayoutId ActiveLayout() const noexcept
    {
        return m_activeLayout;
    }
    [[nodiscard]] std::string_view LocaleBadge() const noexcept;
    [[nodiscard]] bool IsSymPending() const noexcept { return m_symSticky; }
    [[nodiscard]] bool IsShiftPending() const noexcept { return m_shiftSticky; }

    [[nodiscard]] ImeRouteResult ProcessKey(api::input::PhysicalKeyCode key, bool pressed,
                                            api::input::KeyModifiers externalMods = {}) noexcept;

private:
    [[nodiscard]] char32_t TranslateKey(api::input::PhysicalKeyCode key, bool shiftActive,
                                        bool symActive, bool altActive) const noexcept;
    static void EncodeUtf8(char32_t codepoint, ImeRouteResult& out) noexcept;

    api::input::KeyboardLayoutId m_activeLayout{api::input::KeyboardLayoutId::EnglishQwerty};
    bool m_symHeld{false};
    bool m_shiftLeftHeld{false};
    bool m_shiftRightHeld{false};
    bool m_symSticky{false};
    bool m_shiftSticky{false};
};

} // namespace gbx::environment::input_method_service
