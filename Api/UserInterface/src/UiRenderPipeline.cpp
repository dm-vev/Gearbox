#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"

#include <algorithm>

namespace gbx::api::user_interface::tree
{
namespace
{

void PaintNode(const UiTree& tree, NodeId id, graphics::Rgb565Canvas& canvas) noexcept
{
    if (id == kInvalidNode || id >= tree.NodeCount())
    {
        return;
    }
    const UiNode& node = tree.Node(id);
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
        graphics::e72::E72Renderer::FillRectAlpha(
            canvas, node.x, node.y, node.w, node.h,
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
        PaintNode(tree, c, canvas);
    }
}

} // namespace

void UiRenderPipeline::Render(const UiTree& tree, graphics::Rgb565Canvas& canvas) noexcept
{
    if (tree.Root() == kInvalidNode)
    {
        return;
    }
    PaintNode(tree, tree.Root(), canvas);
}

} // namespace gbx::api::user_interface::tree
