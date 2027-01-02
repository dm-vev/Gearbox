// Shared geometry for the four E72 task cards and their touch targets.
#pragma once

#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"
#include <algorithm>
#include <utility>

namespace gbx::api::user_interface::tree::detail
{
namespace carousel
{
inline constexpr int kSlots = 4;
inline constexpr int kLeft = 8;
inline constexpr int kTop = 28;
inline constexpr int kHeight = 79;
inline constexpr int kGap = 5;

[[nodiscard]] constexpr int Pitch(int width) noexcept
{
    return std::max((width - 12) / kSlots, 1);
}

[[nodiscard]] inline std::int8_t Hit(const UiNode& node, int localX, int localY) noexcept
{
    const int pitch = Pitch(node.w);
    const int x = localX - kLeft;
    if (localY < kTop || localY >= kTop + kHeight || x < 0 || x % pitch >= pitch - kGap)
        return -1;
    const int slot = x / pitch;
    return slot < std::min<int>(node.i0, kSlots) ? static_cast<std::int8_t>(slot) : -1;
}
} // namespace carousel

inline void PaintTaskCarousel(const UiNode& node, graphics::Rgb565Canvas& canvas) noexcept
{
    using namespace graphics::e72;
    using R = E72Renderer;
    using F = E72FontFace;
    const auto& th = PaletteFor(node.theme);
    using TaskEntry = std::pair<E72IconId, std::string_view>;
    const auto* tasks = static_cast<const TaskEntry*>(node.userData);
    const auto count =
        static_cast<std::size_t>(std::clamp<std::int32_t>(node.i0, 0, carousel::kSlots));
    const auto cursor = static_cast<std::size_t>(std::max<std::int32_t>(node.i1, 0));
    R::FillRectAlpha(canvas, 0, 0, 320, 216, R::C565(0), 102U);
    R::FillRoundRect(canvas, node.x, node.y, node.w, node.h, 3, R::C565(0xFFFFU));
    R::FillRect(canvas, node.x + 1, node.y + 1, node.w - 2, node.h - 2, R::C565(th.popup));
    R::FillRect(canvas, node.x + 1, node.y + 1, node.w - 2, 24, R::C565(th.base));
    R::DrawTextVertCentered(canvas, node.x + 10, node.y + 1, 24,
                            (node.flags & kFlagUseLightText) != 0U ? "Открытые приложения"
                                                                   : "Open applications",
                            R::C565(th.ink), F::Title16, node.w - 16);
    if (tasks == nullptr)
    {
        return;
    }
    const int slotW = carousel::Pitch(node.w);
    const int cardW = slotW - carousel::kGap;
    if (cardW <= 0)
        return;
    for (std::size_t i = 0U; i < count; ++i)
    {
        const auto& [icon, label] = tasks[i];
        const std::int32_t cx = node.x + carousel::kLeft + static_cast<std::int32_t>(i) * slotW;
        const std::int32_t cy = node.y + carousel::kTop;
        if (i == cursor)
        {
            DrawSelectionCard(canvas, cx, cy, cardW, carousel::kHeight, th);
        }
        const int center = cx + cardW / 2;
        R::DrawIconScaled(canvas, icon, E72IconSize::S44, center, cy + 27, 233U);
        const auto face = i == cursor && R::MeasureText(label, F::Bold14) <= cardW ? F::Bold14
                          : R::MeasureText(label, F::Grid14) <= cardW              ? F::Grid14
                                                                                   : F::Small13;
        R::DrawTextCentered(canvas, center, cy + 68, label, R::C565(th.selected), face, cardW);
    }
}
} // namespace gbx::api::user_interface::tree::detail
