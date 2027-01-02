/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiUserInterface
 * File:   UiRenderPipeline.cpp
 *
 * Scene-graph painter translating laid-out UiTree nodes to RGB565 pixels with
 * full-frame and dirty-rect partial region culling.
 */

#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"

#include "gbx/Api/UserInterface/UiFastRender.hpp"

namespace gbx::api::user_interface::tree
{
namespace
{

[[nodiscard]] bool IsOpaqueNode(const UiNode& node) noexcept
{
    switch (node.kind)
    {
    case UiNodeKind::Paper:
    case UiNodeKind::MapViewport:
        return true;
    case UiNodeKind::Panel:
        return node.alpha == 255U;
    default:
        return false;
    }
}

[[nodiscard]] bool IsClipCoveredByOpaqueNode(const UiTree& tree,
                                             const graphics::Rectangle& clip) noexcept
{
    const std::int32_t cx0 = clip.x;
    const std::int32_t cy0 = clip.y;
    const std::int32_t cx1 = static_cast<std::int32_t>(clip.x) + clip.width;
    const std::int32_t cy1 = static_cast<std::int32_t>(clip.y) + clip.height;
    for (std::size_t i = 0U; i < tree.NodeCount(); ++i)
    {
        const UiNode& n = tree.Node(static_cast<NodeId>(i));
        if (!IsOpaqueNode(n) || n.w <= 0 || n.h <= 0)
        {
            continue;
        }
        const std::int32_t nx1 = static_cast<std::int32_t>(n.x) + n.w;
        const std::int32_t ny1 = static_cast<std::int32_t>(n.y) + n.h;
        if (n.x <= cx0 && n.y <= cy0 && nx1 >= cx1 && ny1 >= cy1)
        {
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool IntersectsClip(const UiNode& node, const graphics::Rectangle& clip) noexcept
{
    if (node.kind == UiNodeKind::Screen || node.kind == UiNodeKind::VStack ||
        node.kind == UiNodeKind::HStack || node.kind == UiNodeKind::Overlay ||
        node.kind == UiNodeKind::PopupMenu || node.kind == UiNodeKind::TaskCarousel)
    {
        return true;
    }
    // Grid labels and rotating badges can extend outside the layout cell.
    const int bleed = node.kind == UiNodeKind::MenuGridItem ? 6 : 0;
    const std::int32_t nx1 = static_cast<std::int32_t>(node.x) + node.w + bleed;
    const std::int32_t ny1 = static_cast<std::int32_t>(node.y) + node.h + bleed;
    const std::int32_t cx1 = static_cast<std::int32_t>(clip.x) + clip.width;
    const std::int32_t cy1 = static_cast<std::int32_t>(clip.y) + clip.height;
    return !(nx1 <= clip.x || cx1 <= node.x - bleed || ny1 <= clip.y || cy1 <= node.y - bleed);
}

void PaintNodeSelf(const UiTree& tree, const UiNode& node, graphics::Rgb565Canvas& canvas,
                   const graphics::Rectangle& clip) noexcept
{
    switch (node.kind)
    {
    case UiNodeKind::Screen:
        if (!IsClipCoveredByOpaqueNode(tree, clip))
        {
            detail::DrawWallpaper(canvas, node.theme);
        }
        return;
    case UiNodeKind::Paper:
        graphics::e72::E72Renderer::FillRect(
            canvas, node.x, node.y, node.w, node.h,
            graphics::e72::E72Renderer::C565(detail::PaletteFor(node.theme).paper));
        return;
    case UiNodeKind::Panel:
        FastFillRectAlpha(canvas, node.x, node.y, node.w, node.h,
                          (node.flags & kFlagDarkBg) != 0U
                              ? graphics::e72::E72Renderer::C565(0x1082U)
                              : (detail::PaletteFor(node.theme).isLight
                                     ? graphics::e72::E72Renderer::C565(0xFFFFU)
                                     : graphics::e72::E72Renderer::C565(0x0000U)),
                          node.alpha);
        return;
    case UiNodeKind::StatusHeader:
    case UiNodeKind::SoftKeyBar:
    case UiNodeKind::Scrollbar:
    case UiNodeKind::DottedDivider:
    case UiNodeKind::SelectionCard:
    case UiNodeKind::AnalogClock:
    case UiNodeKind::StandbyShortcut:
    case UiNodeKind::StandbyRow:
    case UiNodeKind::VoicemailPill:
    case UiNodeKind::MenuGridItem:
    case UiNodeKind::ListRow:
    case UiNodeKind::PopupMenu:
    case UiNodeKind::TaskCarousel:
        detail::PaintChromeNode(tree, node, canvas);
        return;
    case UiNodeKind::Label:
    case UiNodeKind::Icon:
    case UiNodeKind::SettingRow:
    case UiNodeKind::MailFilterBar:
    case UiNodeKind::MailGroupHeader:
    case UiNodeKind::MailItemRow:
    case UiNodeKind::ChatHeader:
    case UiNodeKind::ChatMessage:
    case UiNodeKind::SearchBar:
    case UiNodeKind::TextInput:
    case UiNodeKind::ProgressBar:
    case UiNodeKind::CalendarGrid:
    case UiNodeKind::MapViewport:
    case UiNodeKind::TerminalPane:
    case UiNodeKind::MusicDeckCard:
    case UiNodeKind::PixelViewport:
        detail::PaintAppNode(tree, node, canvas);
        return;
    case UiNodeKind::TabStrip:
    case UiNodeKind::ActionStrip:
    case UiNodeKind::InfoRow:
    case UiNodeKind::EqMeter:
    case UiNodeKind::KeypadGrid:
        detail::PaintExtraNode(tree, node, canvas);
        return;
    case UiNodeKind::VStack:
    case UiNodeKind::HStack:
    case UiNodeKind::Overlay:
        return;
    }
}

void PaintNode(const UiTree& tree, NodeId id, graphics::Rgb565Canvas& canvas,
               const graphics::Rectangle& clip) noexcept
{
    if (id == kInvalidNode || id >= tree.NodeCount())
    {
        return;
    }
    const UiNode& node = tree.Node(id);
    if (!IntersectsClip(node, clip))
    {
        return;
    }
    if (node.kind != UiNodeKind::VStack && node.kind != UiNodeKind::HStack &&
        node.kind != UiNodeKind::Overlay)
    {
        // Text bearings and decorations must respect the same bounds used for dirty culling.
        const bool bounded = node.kind == UiNodeKind::Label || node.kind == UiNodeKind::ListRow ||
                             node.kind == UiNodeKind::InfoRow ||
                             node.kind == UiNodeKind::ChatMessage ||
                             node.kind == UiNodeKind::TextInput;
        if (bounded)
        {
            if (node.w <= 0 || node.h <= 0)
                return;
            canvas.SetClipRect(
                clip.intersection({node.x, node.y, static_cast<std::uint16_t>(node.w),
                                   static_cast<std::uint16_t>(node.h)}));
        }
        PaintNodeSelf(tree, node, canvas, clip);
        if (bounded)
            canvas.SetClipRect(clip);
    }
    for (NodeId c = node.firstChild; c != kInvalidNode; c = tree.Node(c).nextSibling)
    {
        PaintNode(tree, c, canvas, clip);
    }
}

} // namespace

void UiRenderPipeline::Render(const UiTree& tree, graphics::Rgb565Canvas& canvas) noexcept
{
    RenderRegion(tree, canvas, graphics::Rectangle{0, 0, canvas.Width(), canvas.Height()});
}

void UiRenderPipeline::RenderRegion(const UiTree& tree, graphics::Rgb565Canvas& canvas,
                                    const graphics::Rectangle& dirtyRect) noexcept
{
    if (tree.Root() == kInvalidNode || dirtyRect.width == 0U || dirtyRect.height == 0U)
    {
        return;
    }
    const graphics::Rectangle prevClip = canvas.ClipRect();
    canvas.SetClipRect(dirtyRect);
    PaintNode(tree, tree.Root(), canvas, canvas.ClipRect());
    canvas.SetClipRect(prevClip);
}

} // namespace gbx::api::user_interface::tree
