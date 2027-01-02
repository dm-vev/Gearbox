// Gearbox6 OS — laid-out UI tree hit testing and sub-control selection.
#include "gbx/Api/UserInterface/UiGestureRouter.hpp"
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"
#include <algorithm>

namespace gbx::api::user_interface::tree
{
bool UiGestureRouter::IsInteractiveKind(UiNodeKind kind) noexcept
{
    switch (kind)
    {
    case UiNodeKind::PopupMenu:
    case UiNodeKind::TaskCarousel:
    case UiNodeKind::SoftKeyBar:
    case UiNodeKind::TabStrip:
    case UiNodeKind::ActionStrip:
    case UiNodeKind::StandbyShortcut:
    case UiNodeKind::StandbyRow:
    case UiNodeKind::MenuGridItem:
    case UiNodeKind::ListRow:
    case UiNodeKind::SettingRow:
    case UiNodeKind::MailItemRow:
    case UiNodeKind::MailFilterBar:
    case UiNodeKind::MailGroupHeader:
    case UiNodeKind::ChatHeader:
    case UiNodeKind::CalendarGrid:
    case UiNodeKind::ChatMessage:
    case UiNodeKind::SearchBar:
    case UiNodeKind::TextInput:
    case UiNodeKind::InfoRow:
    case UiNodeKind::KeypadGrid:
    case UiNodeKind::MusicDeckCard:
    case UiNodeKind::EqMeter:
        return true;
    default:
        return false;
    }
}

std::int8_t UiGestureRouter::ResolveSubIndex(const UiNode& node, std::int16_t localX,
                                             std::int16_t localY) noexcept
{
    if (node.kind == UiNodeKind::SoftKeyBar && node.w > 0)
    {
        return (localX < node.w / 3) ? 0 : ((localX >= (node.w * 2) / 3) ? 2 : 1);
    }
    if (node.kind == UiNodeKind::TabStrip && node.userData != nullptr && node.w > 0)
    {
        const auto* data = static_cast<const TabStripData*>(node.userData);
        if (data->count > 0U)
        {
            const std::int32_t tabW = std::max<std::int32_t>(node.w / data->count, 1);
            return static_cast<std::int8_t>(
                std::clamp<std::int32_t>(localX / tabW, 0, data->count - 1U));
        }
    }
    if (node.kind == UiNodeKind::PopupMenu && node.i0 > 0)
    {
        const int pad = node.h == 155 ? 6 : 5;
        const int pitch = pad == 6 || node.i0 <= 5 ? 23 : 21;
        const int rows = std::clamp((node.h - 10) / pitch, 1, std::min<int>(node.i0, 6));
        const int row = (localY - pad) / pitch;
        const auto width = node.w - ((pad == 6 || rows < node.i0) ? 19 : 8);
        return localX >= 4 && localX < width + 4 && localY >= pad && row < rows
                   ? static_cast<std::int8_t>(std::max<int>(0, node.i1 - rows + 1) + row)
                   : -1;
    }
    if (node.kind == UiNodeKind::TaskCarousel && node.i0 > 0 && node.w > 12)
    {
        const std::int32_t slot = (localX - 6) / std::max<std::int32_t>((node.w - 12) / 4, 1);
        return (localY >= 29 && localY < 111 && localX >= 6 && slot >= 0 && slot < node.i0)
                   ? static_cast<std::int8_t>(slot)
                   : -1;
    }
    if (node.kind == UiNodeKind::KeypadGrid && localY >= 74)
    {
        if (localX >= 256)
        {
            return (localY < 130) ? 16 : 17;
        }
        const std::int32_t col = (localX - 4) / 63;
        const std::int32_t row = (localY - 74) / 29;
        return (col >= 0 && col < 4 && row >= 0 && row < 4)
                   ? static_cast<std::int8_t>(row * 4 + col)
                   : -1;
    }
    return -1;
}

void UiGestureRouter::HitTestWalk(const UiTree& tree, NodeId id, std::int16_t x, std::int16_t y,
                                  UiHitResult& best) noexcept
{
    if (id == kInvalidNode || id >= tree.NodeCount())
    {
        return;
    }
    const UiNode& node = tree.Node(id);
    const bool inside =
        (x >= node.x) && (y >= node.y) && (x < (node.x + node.w)) && (y < (node.y + node.h));
    if (inside && IsInteractiveKind(node.kind))
    {
        const auto lx = static_cast<std::int16_t>(x - node.x);
        const auto ly = static_cast<std::int16_t>(y - node.y);
        best = UiHitResult{id, node.kind, lx, ly, ResolveSubIndex(node, lx, ly)};
    }
    for (NodeId c = node.firstChild; c != kInvalidNode; c = tree.Node(c).nextSibling)
    {
        HitTestWalk(tree, c, x, y, best);
    }
}

UiHitResult UiGestureRouter::HitTestTree(const UiTree& tree, std::int16_t x,
                                         std::int16_t y) noexcept
{
    UiHitResult best{};
    if (tree.Root() != kInvalidNode)
    {
        HitTestWalk(tree, tree.Root(), x, y, best);
    }
    return best;
}

} // namespace gbx::api::user_interface::tree
