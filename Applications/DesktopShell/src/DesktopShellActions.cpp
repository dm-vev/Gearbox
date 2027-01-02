// Gearbox6 OS - hit testing for composite controls in the application body.
#include "DesktopShellActions.hpp"
#include "DesktopShellMailLayout.hpp"
#include "DesktopShellPimState.hpp"
#include "DesktopShellRssEditor.hpp"
#include "DesktopShellVault.hpp"
namespace gbx::apps::desktop_shell::views
{
namespace
{
using namespace api::user_interface::tree;
using A = ActiveAppId;
using K = ShellKey;
using Hit = UiHitResult;
using u64 = std::uint64_t;
bool PimTap(DesktopShell& sh, const Hit& hit, int x, int y, u64 ms) noexcept
{
    auto* st = sh.ActiveStateAs<pim::State>();
    if (!st)
        return true;
    if (st->unavailable)
    {
        if (y >= 122 && y < 146)
            sh.HandleInput({K::Enter, 0, true}, ms);
        return true;
    }
    if (hit.m_kind == UiNodeKind::SearchBar)
        st->searching = true;
    else if (hit.m_kind == UiNodeKind::CalendarGrid)
        pim::TapCalendar(sh, *st, DesktopShell::LastUiTree().Node(hit.m_nodeId), x, y, ms);
    else
        return false;
    return true;
}

bool MailTap(DesktopShell& sh, const Hit& hit, int x, int y, u64 ms) noexcept
{
    auto* st = sh.ActiveStateAs<mail_detail::InboxState>();
    if (!st)
        return true;
    if (st->folders)
    {
        if (hit.m_kind == UiNodeKind::MailFilterBar &&
            (DesktopShell::LastUiTree().Node(hit.m_nodeId).flags & kFlagExpanded))
        {
            st->folderCursor = static_cast<std::uint8_t>((y - 25) / 32);
            sh.HandleInput({K::Enter, 0, true}, ms);
        }
        else
            st->folders = false;
        return true;
    }
    if (st->sms)
    {
        if (y >= 21)
            st->editingBody = y >= 70;
        return true;
    }
    if (hit.m_kind == UiNodeKind::MailFilterBar)
    {
        if (x >= 25 && x < 155)
            sh.HandleInput({K::Char, 'f', true}, ms);
        if (x >= 165 && x < 295)
        {
            if (mail_detail::Pending(*st))
                sh.HandleInput({K::Enter, 0, true}, ms);
            else
            {
                st->oldestFirst = !st->oldestFirst;
                sh.SetActiveCursor(0);
            }
        }
        if (x >= 300)
            sh.HandleInput({K::Char, 'c', true}, ms);
        return true;
    }
    if (st->composeOpen && hit.m_kind == UiNodeKind::TextInput)
    {
        const auto& field = DesktopShell::LastUiTree().Node(hit.m_nodeId);
        if (field.flags & kFlagExpanded)
        {
            st->suggestion = static_cast<std::size_t>((y - 70) / 23);
            sh.HandleInput({K::Right, 0, true}, ms);
        }
        else
            st->composeField = static_cast<std::uint8_t>(field.i0);
        return true;
    }
    return false;
}

bool MeshTap(DesktopShell& sh, const Hit& hit) noexcept
{
    auto* box = sh.ActiveStateAs<live_comms::MeshLiveBox>();
    if (!box)
        return false;
    auto& st = box->state;
    auto& mesh = st.Controller();
    if (hit.m_kind == UiNodeKind::TabStrip && hit.m_subIndex >= 0)
    {
        const auto idx = static_cast<std::uint8_t>(hit.m_subIndex);
        if (st.live)
        {
            sh.SetActiveSubTab(idx);
            sh.SetActiveCursor(idx == mesh_detail::kTabChats ? mesh.SelectedThreadIndex() : 0U);
        }
        else if (idx == 2)
        {
            sh.SetActiveSubTab(mesh_detail::kTabNodes);
            sh.SetActiveCursor(0);
        }
        else if (mesh.SelectThread(idx).is_ok())
            st.ui.channelTab = idx;
        return true;
    }
    if (st.live && sh.ActiveSubTab() == mesh_detail::kTabChats &&
        hit.m_kind == UiNodeKind::ChatMessage)
    {
        const auto& row = DesktopShell::LastUiTree().Node(hit.m_nodeId);
        const auto idx = static_cast<std::size_t>(row.i2);
        const auto* thread = mesh.ThreadAt(idx);
        if (thread && !thread->parked && mesh.SelectThread(idx).is_ok())
        {
            mesh.MarkActiveRead();
            sh.SetActiveCursor(idx);
            sh.LiveContext()->mesh->Changed();
        }
        return true;
    }
    return false;
}
bool FileTap(DesktopShell& sh, int x, int y, u64 ms) noexcept
{
    const auto& tree = DesktopShell::LastUiTree();
    std::size_t index = 0;
    for (std::size_t i = 0; i < tree.NodeCount(); ++i)
    {
        const auto& row = tree.Node(static_cast<NodeId>(i));
        if (row.kind != UiNodeKind::ProgressBar)
            continue;
        if (x >= row.x && x < row.x + row.w && y >= row.y && y < row.y + row.h)
        {
            sh.SetActiveCursor(index);
            sh.HandleInput({K::Enter, 0, true}, ms);
            return true;
        }
        ++index;
    }
    return false;
}
} // namespace
bool AppControlTap(DesktopShell& sh, const Hit& hit, int x, int y, u64 ms) noexcept
{
    const auto app = sh.CurrentApp();
    if (app == A::PocketPim)
        return PimTap(sh, hit, x, y, ms);
    if (app == A::MailClient)
        return MailTap(sh, hit, x, y, ms);
    if (app == A::MeshCommunicator)
        return MeshTap(sh, hit);
    if (app == A::FileManager)
        return FileTap(sh, x, y, ms);
    if (app == A::TelegramCommunicator)
    {
        if (hit.m_kind == UiNodeKind::ChatHeader && hit.m_localX < 22)
        {
            sh.HandleInput({K::Back, 0, true}, ms);
            return true;
        }
        if (hit.m_kind == UiNodeKind::TextInput && hit.m_localX >= 286)
        {
            sh.HandleInput({K::Enter, 0, true}, ms);
            return true;
        }
    }
    if (app == A::SecurityVault && hit.m_kind == UiNodeKind::InfoRow)
    {
        const auto& row = DesktopShell::LastUiTree().Node(hit.m_nodeId);
        const auto* vb = sh.ActiveStateAs<vault_ui::Bundle>();
        if (vb && row.i0 == vb->FormActionId())
            sh.HandleInput({hit.m_localX < row.w / 2 ? K::Enter : K::Back, 0, true}, ms);
        return true;
    }
    if (app == A::Clock && hit.m_kind == UiNodeKind::KeypadGrid)
    {
        const auto dx = hit.m_localX - 7;
        if (dx >= 0 && dx < 312 && dx % 104 < 98 && hit.m_localY >= 62 && hit.m_localY < 88)
            sh.HandleInput({K::Char, static_cast<char>('0' + dx / 104), true}, ms);
        return true;
    }
    return false;
}

std::string_view LeftAction(const DesktopShell& sh) noexcept
{
    switch (sh.CurrentApp())
    {
    case A::Calculator:
        if (sh.ActiveSubTab() != 2)
            return sh.ActiveSubTab() == 0 ? "Tape" : "Convert";
        break;
    case A::Clock:
        return sh.ActiveSubTab() == 0   ? "Alarms"
               : sh.ActiveSubTab() == 1 ? "Edit"
               : sh.ActiveSubTab() == 2 ? "Timer"
                                        : "Select";
    case A::MailClient:
        if (auto* st = sh.ActiveStateAs<mail_detail::InboxState>(); st)
        {
            if (st->folders)
                return "Select";
            if (st->sms)
                return "Next field";
            if (st->composeOpen)
                return st->live ? "Save draft" : "Send";
        }
        break;
    case A::RssReader:
        if (auto* st = sh.ActiveStateAs<rss_detail::RssViewState>(); st && st->editing)
            return "Add feed";
        break;
    case A::PocketPim:
        if (auto* st = sh.ActiveStateAs<pim::State>(); st && st->unavailable)
            return sh.Tr("Retry", "Повторить");
        break;
    case A::Profiles:
        return sh.ActiveSubTab() == 2 ? sh.Tr("Boot", "Загрузка") : sh.Tr("Select", "Выбрать");
    case A::SecurityVault:
        return "Select";
    case A::NativeGames:
        return "Pause/play";
    case A::Roguelike:
        return "Action";
    case A::Emulators:
        return sh.ActiveSubTab() == 1 ? "Open" : "Games";
    default:
        break;
    }
    return sh.Tr("Options", "Функции");
}
} // namespace gbx::apps::desktop_shell::views
