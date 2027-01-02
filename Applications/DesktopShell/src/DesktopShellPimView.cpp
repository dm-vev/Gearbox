// Gearbox6 OS — shell routing and transactions for the four Pocket PIM collections.
#include "DesktopShellPimState.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace pim
{
void State::Report(Status status) noexcept
{
    switch (status.code())
    {
    case StatusCode::InvalidArgument:
        notice = "Enter a valid name or title";
        break;
    case StatusCode::OutOfMemory:
        notice = "Collection full";
        break;
    case StatusCode::BufferTooSmall:
        notice = "Record too large";
        break;
    default:
        notice = "Save failed · check SD";
        break;
    }
}

bool State::Publish(DesktopShell& sh, Status result) noexcept
{
    if (result.is_ok() && !demo)
    {
        auto* ctx = sh.LiveContext();
        if (!ctx || !ctx->pimPort || unavailable)
        {
            notice = "Storage unavailable";
            return false;
        }
        result = Sync::Save(kind, pending, *ctx->pimPort, io);
    }
    if (!result.is_ok())
    {
        Report(result);
        return false;
    }
    model = pending;
    page = Page::List;
    menu = Menu::None;
    return true;
}

void Load(DesktopShell& sh, State& st) noexcept
{
    auto* ctx = sh.LiveContext();
    st.demo = ctx == nullptr;
    const auto& clock = sh.LiveClock();
    st.selectedDay = Date::days_from_civil(clock.year, clock.month, clock.day);
    if (st.demo)
    {
        SeedPimDefaults(st.model);
        st.selection[0] = 3;
        st.selection[3] = 1;
        return;
    }
    st.unavailable = !ctx->pimPort;
    if (!ctx->pimPort)
    {
        st.notice = "PIM storage unavailable";
        return;
    }
    const auto status = Sync::LoadAll(st.pending, *ctx->pimPort, st.io);
    st.unavailable = !status.is_ok();
    if (st.unavailable)
    {
        st.notice = "Cannot load PIM · check SD";
        return;
    }
    st.notice = {};
    st.model = st.pending;
}

bool Back(DesktopShell& sh, State& st, Key key) noexcept
{
    if (key != Key::Back)
    {
        return false;
    }
    if (st.menu != Menu::None)
    {
        st.menu = Menu::None;
    }
    else if (st.page != Page::List)
    {
        st.page = Page::List;
    }
    else if (st.kind == Kind::Contact && (st.queryLength || st.searching))
    {
        st.queryLength = 0;
        st.searching = false;
        st.Cursor() = 0;
    }
    else
    {
        sh.ReturnHome();
    }
    return true;
}
} // namespace pim

void InitPimView(DesktopShell& sh, std::uint64_t) noexcept
{
    auto* st = sh.EmplaceActiveState<pim::State>();
    pim::Load(sh, *st);
}

void HandlePimInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    using namespace pim;
    auto* st = sh.ActiveStateAs<State>();
    if (!st)
    {
        return;
    }
    const auto tab = sh.ActiveSubTab() % 4U;
    if (st->kind != static_cast<Kind>(tab))
    {
        st->page = Page::List;
        st->menu = Menu::None;
        st->kind = static_cast<Kind>(tab);
    }
    if (!st->unavailable)
    {
        st->notice = {};
    }
    if (Back(sh, *st, ev.key))
    {
        return;
    }
    if (st->unavailable)
    {
        if (ev.key == Key::Enter || ev.key == Key::Menu)
        {
            Load(sh, *st);
        }
        return;
    }
    if (st->page == Page::Edit)
    {
        return Edit(sh, *st, ev);
    }
    if (ev.key == Key::Tab && st->menu == Menu::None)
    {
        st->page = Page::List;
        if (tab == 3 && !st->mode)
        {
            st->mode = 1;
            return;
        }
        constexpr std::uint8_t next[]{3, 2, 0, 1};
        st->mode = 0;
        sh.SetActiveSubTab(next[tab]);
        st->kind = static_cast<Kind>(next[tab]);
        sh.SetActiveCursor(st->Cursor());
        return;
    }
    HandleActions(sh, *st, ev, nowMs);
}

void BuildPimNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    using namespace pim;
    const auto* st = sh.ActiveStateAs<State>();
    if (!st)
    {
        return;
    }
    const auto kind = static_cast<Kind>(sh.ActiveSubTab() % 4U);
    if (kind != Kind::Event || st->page != Page::List || st->unavailable)
    {
        pim_layout::Frame(b, body, sh.ActiveTitle());
    }
    if (st->unavailable)
    {
        Message(b, body, st->notice);
        Message(b, body, "Enter to retry", 122);
        return;
    }
    if (st->page != Page::List)
    {
        ShowForm(*st, b, body);
    }
    else if (kind == Kind::Contact)
    {
        ShowContacts(*st, b, body);
    }
    else if (kind == Kind::Event)
    {
        ShowCalendar(sh, *st, b, body);
    }
    else
    {
        ShowText(*st, kind, b, body);
    }
    if (!st->notice.empty())
    {
        Message(b, body, st->notice, 193);
    }
    if (st->menu != Menu::None)
    {
        ShowMenu(*st, b, body);
    }
}
} // namespace gbx::apps::desktop_shell::views
