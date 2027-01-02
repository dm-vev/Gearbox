// Gearbox6 OS | DesktopShell | Transactional waypoint actions and GPX selection.
#include "DesktopShellMapsState.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::apps::desktop_shell::views::maps_detail
{
bool MapListTouch(DesktopShell& shell, MapsViewState& st, bool tap, int x, int y,
                  std::uint64_t now) noexcept
{
    if (!tap)
        return false;
    if (st.popupOpen)
    {
        const auto n = static_cast<int>(st.Options().size());
        const int step = n > 5 ? 21 : 23, top = 211 - step * n;
        if (x < 4 || x > 172 || y < top || y >= 211)
        {
            st.popupOpen = false;
            return true;
        }
        st.popupCursor = static_cast<std::size_t>((y - top) / step);
    }
    else if (st.editing || st.confirmDelete)
    {
        const auto key = y >= 96 ? ShellKey::Back : ShellKey::Enter;
        shell.HandleInput({key, 0, true}, now);
        return true;
    }
    else
    {
        if (y < 46 || y >= 214)
            return true;
        const auto cur = shell.ActiveCursor();
        const auto i = (cur > 3 ? cur - 3 : 0) + static_cast<std::size_t>((y - 46) / 42);
        const auto n = st.browsing
                           ? st.browser.Count()
                           : st.Viewer().GetWaypointCount() + (st.liveMode ? 0 : kSeedPins.size());
        if (i >= n)
            return true;
        shell.SetActiveCursor(i);
    }
    shell.HandleInput({ShellKey::Enter, 0, true}, now);
    return true;
}
void RefreshCache(MapsViewState& st) noexcept
{
    (void)st.cache.assign("Unavailable");
    if (!st.storage)
        return;
    const auto n = offline_maps::TileCacheBytes(*st.storage);
    if (!n)
        return;
    std::array<char, 32> buf{};
    foundation::BufferWriter w{buf};
    auto bytes = *n;
    std::uint64_t unit = 1;
    std::string_view suffix = " B";
    for (auto label : {" KiB", " MiB", " GiB", " TiB"})
    {
        if (bytes / unit < 1024U)
            break;
        unit *= 1024U;
        suffix = label;
    }
    w.write_u64(bytes / unit);
    if (bytes % unit)
        w.write(".").write_u64((bytes % unit) * 10 / unit);
    (void)st.cache.assign(w.write(suffix).view());
}

void BrowseTracks(DesktopShell& shell, MapsViewState& st) noexcept
{
    st.browsing = true;
    st.notice = {};
    shell.SetActiveCursor(0);
    if (!st.storage)
        st.notice = "GPX storage unavailable";
    else if (auto status = st.browser.Refresh(*st.storage); !status.is_ok())
        st.notice = status.code() == foundation::StatusCode::NotFound ? "No GPX files"
                                                                      : "Cannot list tracks";
}

static void Select(DesktopShell& shell, MapsViewState& st,
                   const offline_maps::Waypoint& pin) noexcept
{
    st.targetId = pin.id;
    st.targetLatE7 = pin.latE7;
    st.targetLonE7 = pin.lonE7;
    (void)st.targetName.assign(pin.name.view());
    st.track.count = 0;
    st.hasTarget = st.routeActive = true;
    st.panX = st.panY = 0;
    (void)st.Viewer().CenterOnWaypoint(pin.id);
    st.tab = kTabMap;
    shell.SetActiveCursor(0);
}

void PinAction(DesktopShell& shell, MapsViewState& st, std::size_t action) noexcept
{
    st.notice = {};
    if (st.liveMode && !st.pinsReady)
    {
        st.notice = "Waypoint storage unavailable";
        return;
    }
    auto& view = st.Viewer();
    const auto index = shell.ActiveCursor();
    auto& next = st.candidate;
    next = view;
    if (action == 0)
    {
        foundation::StaticString<23> name{"WP-0"};
        (void)name.append_unsigned(view.NextWaypointId());
        if (!next.SaveWaypoint(name.view(), view.GetCenterLatE7(), view.GetCenterLonE7(),
                               view.GetZoom()))
        {
            st.notice = "Waypoints full";
            return;
        }
    }
    else
    {
        if (index >= view.GetWaypointCount())
            return;
        const auto& pin = view.WaypointAt(index);
        if (action == 1 && !st.editing)
        {
            st.editing = true;
            st.draft = pin.name;
            return;
        }
        if (action == 3 && !st.confirmDelete)
        {
            st.confirmDelete = true;
            return;
        }
        auto result =
            action == 3
                ? next.DeleteWaypoint(pin.id)
                : next.UpdateWaypoint(pin.id, action == 1 ? st.draft.view() : pin.name.view(),
                                      action == 1 ? pin.latE7 : view.GetCenterLatE7(),
                                      action == 1 ? pin.lonE7 : view.GetCenterLonE7(),
                                      action == 1 ? pin.zoom : view.GetZoom());
        if (!result.is_ok())
        {
            st.notice = "Invalid waypoint";
            return;
        }
    }
    if (st.liveMode && !st.pins.Save(*st.storage, next).is_ok())
    {
        st.notice = "Save failed";
        return;
    }
    if (action && st.targetId == view.WaypointAt(index).id)
    {
        if (action == 3)
            st.routeActive = st.hasTarget = false;
        else
        {
            const auto& updated = next.WaypointAt(index);
            st.targetLatE7 = updated.latE7;
            st.targetLonE7 = updated.lonE7;
            (void)st.targetName.assign(updated.name.view());
        }
    }
    st.editing = st.confirmDelete = false;
    view = next;
    const auto count = view.GetWaypointCount();
    if (st.liveMode)
    {
        shell.SetActiveCursor(count ? std::min(action ? index : count - 1, count - 1) : 0U);
        st.notice = action == 3 ? "Waypoint deleted" : "Waypoint saved";
    }
}

void HandlePinsInput(DesktopShell& shell, MapsViewState& st, const ShellInputEvent& ev) noexcept
{
    const std::size_t seeds = st.liveMode ? 0 : kSeedPins.size();
    const auto total = seeds + st.Viewer().GetWaypointCount();
    if (st.liveMode && ev.key == ShellKey::Char)
    {
        switch (foundation::AsciiText::ToLower(ev.ascii))
        {
        case 'w':
            return PinAction(shell, st, 0);
        case 'e':
            return PinAction(shell, st, 1);
        case 'm':
            return PinAction(shell, st, 2);
        case 'd':
            return PinAction(shell, st, 3);
        default:
            return;
        }
    }
    if (!total)
        return;
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
        return StepCursor(shell, ev.key, total);
    if (ev.key != ShellKey::Enter)
        return;
    const auto i = std::min(shell.ActiveCursor(), total - 1);
    if (i >= seeds)
        return Select(shell, st, st.Viewer().WaypointAt(i - seeds));
    st.panX = kSeedPins[i].panX;
    st.panY = kSeedPins[i].panY;
    st.tab = kTabMap;
    shell.SetActiveCursor(0);
}

void HandleMapDialog(DesktopShell& shell, MapsViewState& st, const ShellInputEvent& ev) noexcept
{
    if (ev.key == ShellKey::Back)
    {
        st.notice = {};
        st.editing = st.confirmDelete = st.browsing = false;
        if (shell.ActiveCursor() >= st.Viewer().GetWaypointCount())
            shell.SetActiveCursor(0);
        return;
    }
    if (st.editing || st.confirmDelete)
    {
        if (ev.key == ShellKey::Enter)
            return PinAction(shell, st, st.editing ? 1 : 3);
        if (!st.editing)
            return;
        if (ev.key == ShellKey::Backspace && !st.draft.empty())
        {
            auto tmp = st.draft;
            (void)st.draft.assign(tmp.view().substr(
                0, foundation::utf8::safe_prefix_length(tmp.view(), tmp.size() - 1)));
        }
        if (ev.key == ShellKey::Char && ev.ascii >= 32)
            (void)st.draft.append_char(ev.ascii);
        return;
    }
    if (!st.storage || !st.browser.Count())
        return;
    if (ev.key == ShellKey::Up || ev.key == ShellKey::Down)
        return StepCursor(shell, ev.key, st.browser.Count());
    if (ev.key != ShellKey::Enter)
        return;
    if (!st.browser.Load(*st.storage, shell.ActiveCursor(), st.track).is_ok())
    {
        st.notice = "Invalid or unreadable GPX";
        return;
    }
    st.notice = {};
    st.track.Fit(st.Viewer());
    st.browsing = st.hasTarget = false;
    st.targetId = 0;
    st.routeActive = true;
    st.tab = kTabRoute;
    st.panX = st.panY = 0;
    shell.SetActiveCursor(0);
}
} // namespace gbx::apps::desktop_shell::views::maps_detail
