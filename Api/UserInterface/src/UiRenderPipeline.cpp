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

[[nodiscard]] bool IntersectsClip(const UiNode& node, const graphics::Rectangle& clip) noexcept
{
    if (node.kind == UiNodeKind::Screen || node.kind == UiNodeKind::VStack ||
        node.kind == UiNodeKind::HStack || node.kind == UiNodeKind::Overlay ||
        node.kind == UiNodeKind::PopupMenu || node.kind == UiNodeKind::TaskCarousel)
    {
        return true;
    }
    const std::int32_t nx1 = static_cast<std::int32_t>(node.x) + node.w;
    const std::int32_t ny1 = static_cast<std::int32_t>(node.y) + node.h;
    const std::int32_t cx1 = static_cast<std::int32_t>(clip.x) + clip.width;
    const std::int32_t cy1 = static_cast<std::int32_t>(clip.y) + clip.height;
    return !(nx1 <= clip.x || cx1 <= node.x || ny1 <= clip.y || cy1 <= node.y);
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
    const auto& th = detail::PaletteFor(node.theme);
    switch (node.kind)
    {
    case UiNodeKind::Screen:
        detail::DrawWallpaper(canvas, node.theme);
        break;
    case UiNodeKind::Paper:
        graphics::e72::E72Renderer::FillRect(canvas, node.x, node.y, node.w, node.h,
                                             graphics::e72::E72Renderer::C565(th.paper));
        break;
    case UiNodeKind::Panel:
        FastFillRectAlpha(canvas, node.x, node.y, node.w, node.h,
                          (node.flags & kFlagDarkBg) != 0U
                              ? graphics::e72::E72Renderer::C565(0x1082U)
                              : (th.isLight ? graphics::e72::E72Renderer::C565(0xFFFFU)
                                            : graphics::e72::E72Renderer::C565(0x0000U)),
                          node.alpha);
        break;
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
        break;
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
        break;
    case UiNodeKind::TabStrip:
    case UiNodeKind::ActionStrip:
    case UiNodeKind::InfoRow:
    case UiNodeKind::EqMeter:
    case UiNodeKind::KeypadGrid:
        detail::PaintExtraNode(tree, node, canvas);
        break;
    case UiNodeKind::VStack:
    case UiNodeKind::HStack:
    case UiNodeKind::Overlay:
        break;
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
