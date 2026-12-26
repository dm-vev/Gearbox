#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"

#include <algorithm>
#include <array>
#include <span>

#include "gbx/Applications/PocketPim/PimNotebookModel.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::apps::desktop_shell::views
{
namespace
{

using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using foundation::AsciiText;
using foundation::BufferWriter;
constexpr std::size_t kVis = 4U, kMaxC = pocket_pim::PimNotebookModel::kMaxContacts;
constexpr std::array<std::string_view, 7U> kDays{
    "Fri 27/11/2009", "Sat 28/11/2009", "Sun 29/11/2009", "Mon 30/11/2009",
    "Tue 01/12/2009", "Wed 02/12/2009", "Thu 03/12/2009"};
constexpr std::array<std::string_view, 5U> kGroups{"Mesh Ops", "Field Team", "RF Lab", "Relay",
                                                   "Home"};
constexpr std::array<std::uint16_t, 4U> kEvCols{0x4BF6U, 0x2D48U, 0xC988U, 0x3B91U};
struct PimViewState
{
    pocket_pim::PimNotebookModel model{};
    std::array<char, 28U> search{};
    std::array<char, 40U> noteDraft{};
    std::size_t searchLen{0U}, draftLen{0U};
    std::uint32_t quickSeq{1U};
    std::uint8_t dayOffset{0U};
    bool detailOpen{false};
};

void AddRow(UiBuilder& b, NodeId p, std::string_view t, std::string_view badge, E72IconId ic,
            std::int16_t h, bool sel) noexcept
{
    const NodeId row = b.AddNode(p, UiNodeKind::ListRow, h, UiSizeMode::Fixed);
    auto& rn = b.Tree().Node(row);
    rn.icon = ic, rn.iconSize = E72IconSize::S32, rn.font = E72FontFace::Row17;
    rn.i0 = rn.i1 = 1, rn.flags |= sel ? kFlagSelected : kFlagDarkBg;
    b.SetTexts(row, t, badge);
}

std::size_t FilterContacts(const PimViewState& st, std::span<std::size_t> out) noexcept
{
    const std::string_view q{st.search.data(), st.searchLen};
    std::size_t n = 0U;
    for (std::size_t i = 0U; i < st.model.GetContactCount() && n < out.size(); ++i)
    {
        const auto c = st.model.GetContactAt(i);
        const bool ok = c.has_value() &&
                        (q.empty() || AsciiText::ContainsIgnoreCase(c.value().name.view(), q) ||
                         AsciiText::ContainsIgnoreCase(c.value().handle.view(), q) ||
                         AsciiText::ContainsIgnoreCase(c.value().phone.view(), q));
        n += ok ? (out[n] = i, 1U) : 0U;
    }
    return n;
}

void AppendDraft(PimViewState& st, std::size_t idx) noexcept
{
    if (const auto n = st.model.GetNoteAt(idx); n.has_value())
    {
        const foundation::StaticString<31U> title{n.value().title.view()};
        std::array<char, 192U> buf{};
        BufferWriter w{buf};
        w.write(n.value().body.view())
            .write(n.value().body.empty() ? "" : " ")
            .write({st.noteDraft.data(), st.draftLen});
        (void)st.model.UpdateNote(n.value().id, title.view(), w.view(), st.dayOffset + 1U);
        st.noteDraft[0U] = '\0', st.draftLen = 0U;
    }
}

void HandleContacts(DesktopShell& sh, PimViewState& st, const ShellInputEvent& ev) noexcept
{
    std::array<std::size_t, kMaxC> hits{};
    const std::size_t cnt = FilterContacts(st, hits);
    if (st.detailOpen)
    {
        st.detailOpen = (ev.key != ShellKey::Enter && ev.key != ShellKey::Back);
        return;
    }
    EditLineInput(st.search.data(), st.search.size(), st.searchLen, ev)
        ? sh.SetActiveCursor(0U)
        : (ev.key == ShellKey::Enter && cnt > 0U ? (st.detailOpen = true, void())
                                                 : StepCursor(sh, ev.key, cnt));
}

void HandleNotes(DesktopShell& sh, PimViewState& st, const ShellInputEvent& ev) noexcept
{
    const std::size_t cnt = st.model.GetNoteCount();
    const std::size_t idx = cnt > 0U ? std::min(sh.ActiveCursor(), cnt - 1U) : 0U;
    if (st.detailOpen)
    {
        const bool ed = EditLineInput(st.noteDraft.data(), st.noteDraft.size(), st.draftLen, ev);
        return (!ed && ev.key == ShellKey::Enter && st.draftLen > 0U && cnt > 0U)
                   ? AppendDraft(st, idx)
                   : void();
    }
    std::array<char, 24U> tb{};
    const bool add = (ev.key == ShellKey::Char && (ev.ascii == 'n' || ev.ascii == 'N'));
    add ? ((void)st.model.AddNote(BufferWriter{tb}.write("Note ").write_u64(st.quickSeq++).view(),
                                  "Field memo.", st.dayOffset + 1U),
           sh.SetActiveCursor(st.model.GetNoteCount() > 0U ? st.model.GetNoteCount() - 1U : 0U))
        : ((ev.key == ShellKey::Enter && cnt > 0U) ? (st.detailOpen = true, void())
                                                   : StepCursor(sh, ev.key, cnt));
}

void HandleTasks(DesktopShell& sh, PimViewState& st, const ShellInputEvent& ev) noexcept
{
    const std::size_t cnt = st.model.GetTaskCount();
    const char ch = (ev.key == ShellKey::Char) ? ev.ascii : '\0';
    if (ev.key == ShellKey::Enter && cnt > 0U)
    {
        const auto tk = st.model.GetTaskAt(std::min(sh.ActiveCursor(), cnt - 1U));
        tk.has_value() ? (void)st.model.SetTaskCompleted(tk.value().id, !tk.value().completed)
                       : void();
    }
    else if (ch == 's' || ch == 'S')
    {
        st.model.SortTasksByPriority(), sh.SetActiveCursor(0U);
    }
    else if (ch == 'n' || ch == 'N')
    {
        std::array<char, 24U> tb{};
        const auto p = static_cast<std::uint8_t>((st.quickSeq % 3U) + 1U);
        (void)st.model.AddTask(BufferWriter{tb}.write("Task #").write_u64(st.quickSeq++).view(), p,
                               st.dayOffset + 1U);
        sh.SetActiveCursor(st.model.GetTaskCount() > 0U ? st.model.GetTaskCount() - 1U : 0U);
    }
    else
    {
        StepCursor(sh, ev.key, cnt);
    }
}

void HandleCalendar(DesktopShell& sh, PimViewState& st, const ShellInputEvent& ev) noexcept
{
    std::array<std::size_t, 8U> hits{};
    const std::size_t cnt = st.model.QueryEventsForDay(st.dayOffset + 1U, hits);
    if (st.detailOpen)
    {
        st.detailOpen = (ev.key != ShellKey::Enter && ev.key != ShellKey::Back);
    }
    else if (ev.key == ShellKey::Left || ev.key == ShellKey::Right)
    {
        st.dayOffset =
            static_cast<std::uint8_t>((st.dayOffset + (ev.key == ShellKey::Left ? 6U : 1U)) % 7U);
        sh.SetActiveCursor(0U);
    }
    else if (ev.key == ShellKey::Char && (ev.ascii == 'n' || ev.ascii == 'N'))
    {
        std::array<char, 24U> tb{};
        const auto start = static_cast<std::uint16_t>(480U + (cnt % 5U) * 120U);
        (void)st.model.AddEvent(st.dayOffset + 1U, start, 45U,
                                BufferWriter{tb}.write("Sync #").write_u64(st.quickSeq++).view());
    }
    else
    {
        (ev.key == ShellKey::Enter && cnt > 0U) ? (st.detailOpen = true, void())
                                                : StepCursor(sh, ev.key, cnt > 0U ? cnt : 1U);
    }
}

void BuildContacts(const DesktopShell& sh, const PimViewState& st, UiBuilder& b,
                   NodeId body) noexcept
{
    std::array<std::size_t, kMaxC> hits{};
    const std::size_t cnt = FilterContacts(st, hits);
    const std::size_t cur = cnt > 0U ? std::min(sh.ActiveCursor(), cnt - 1U) : 0U;
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    if (st.detailOpen && cnt > 0U)
    {
        if (const auto c = st.model.GetContactAt(hits[cur]); c.has_value())
        {
            AddInfoRow(b, paper, "Name", c.value().name.view(), true, true);
            AddInfoRow(b, paper, "Handle", c.value().handle.view(), false, true);
            AddInfoRow(b, paper, "Phone", c.value().phone.view(), false, true);
            AddInfoRow(b, paper, "Group", kGroups[hits[cur] % kGroups.size()], false, true);
        }
        return AddActionStrip(b, body, {"[Back]"}, 0);
    }
    for (std::size_t i = cur >= kVis ? cur - kVis + 1U : 0U, r = 0U; r < kVis && i < cnt; ++i, ++r)
    {
        if (const auto c = st.model.GetContactAt(hits[i]); c.has_value())
        {
            AddRow(b, paper, c.value().name.view(), c.value().phone.view(), E72IconId::Contacts, 34,
                   i == cur);
        }
    }
    b.SetTexts(b.AddNode(body, UiNodeKind::SearchBar, 30, UiSizeMode::Fixed),
               {st.search.data(), st.searchLen});
}

void BuildNoteTaskRows(const DesktopShell& sh, const PimViewState& st, UiBuilder& b, NodeId body,
                       bool isTasks) noexcept
{
    const std::size_t cnt = isTasks ? st.model.GetTaskCount() : st.model.GetNoteCount();
    const std::size_t cur = cnt > 0U ? std::min(sh.ActiveCursor(), cnt - 1U) : 0U;
    if (!isTasks && st.detailOpen && cnt > 0U)
    {
        if (const auto n = st.model.GetNoteAt(cur); n.has_value())
        {
            std::array<char, 16U> mb{};
            AddDetailPaper(b, body, n.value().title.view(),
                           BufferWriter{mb}.write("Day ").write_u64(n.value().updatedDayKey).view(),
                           n.value().body.view());
        }
        b.SetTexts(b.AddNode(body, UiNodeKind::TextInput, 24, UiSizeMode::Fixed),
                   st.draftLen ? std::string_view{st.noteDraft.data(), st.draftLen}
                               : "Type to append...");
        return AddActionStrip(b, body, {"[Enter:Append]", "[Back]"}, 0);
    }
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    for (std::size_t i = cur >= kVis ? cur - kVis + 1U : 0U, r = 0U; r < kVis && i < cnt; ++i, ++r)
    {
        std::array<char, 56U> lb{};
        std::array<char, 12U> bb{};
        if (isTasks)
        {
            if (const auto tk = st.model.GetTaskAt(i); tk.has_value())
            {
                AddRow(b, paper,
                       BufferWriter{lb}
                           .write(tk.value().completed ? "[x] " : "[ ] ")
                           .write(tk.value().title.view())
                           .view(),
                       BufferWriter{bb}.write("P").write_u64(tk.value().priority).view(),
                       E72IconId::Notes, 36, i == cur);
            }
        }
        else if (const auto n = st.model.GetNoteAt(i); n.has_value())
        {
            AddRow(b, paper, n.value().title.view(),
                   BufferWriter{bb}.write("D").write_u64(n.value().updatedDayKey).view(),
                   E72IconId::Notes, 36, i == cur);
        }
    }
    isTasks ? AddActionStrip(b, body, {"[Enter:Toggle]", "[s:Sort]", "[n:New]"})
            : AddActionStrip(b, body, {"[Enter:Open]", "[n:New]"});
}

void BuildCalendar(const DesktopShell& sh, const PimViewState& st, UiBuilder& b,
                   NodeId body) noexcept
{
    std::array<std::size_t, 6U> hits{};
    const std::size_t cnt = st.model.QueryEventsForDay(st.dayOffset + 1U, hits);
    const std::size_t cur = cnt > 0U ? std::min(sh.ActiveCursor(), cnt - 1U) : 0U;
    const std::string_view dayText = kDays[st.dayOffset % kDays.size()];
    if (st.detailOpen && cnt > 0U)
    {
        if (const auto ev = st.model.GetEventAt(hits[cur]); ev.has_value())
        {
            std::array<char, 40U> mb{}, bb{};
            const std::uint32_t hh = ev.value().startMinute / 60U,
                                mm = ev.value().startMinute % 60U;
            BufferWriter mw{mb};
            mw.write(dayText)
                .write(hh < 10U ? " 0" : " ")
                .write_u64(hh)
                .write(mm < 10U ? ":0" : ":")
                .write_u64(mm);
            AddDetailPaper(b, body, ev.value().title.view(), mw.view(),
                           BufferWriter{bb}
                               .write("Dur: ")
                               .write_u64(ev.value().durationMinutes)
                               .write("m")
                               .view());
        }
        return AddActionStrip(b, body, {"[Back]"}, 0);
    }
    auto& sc = SharedScratch();
    sc.calOverlay = {.dayLabel = dayText};
    std::int32_t selSlot = -1;
    for (std::size_t i = 0U; i < cnt && i < sc.calOverlay.events.size(); ++i)
    {
        if (const auto ev = st.model.GetEventAt(hits[i]); ev.has_value())
        {
            const auto sl = static_cast<std::uint8_t>(std::clamp<std::int32_t>(
                (static_cast<std::int32_t>(ev.value().startMinute) - 480) / 120, 0, 4));
            (void)sc.labels[i].assign(ev.value().title.view());
            sc.calOverlay.events[sc.calOverlay.eventCount++] = {sl, 1U, kEvCols[i % kEvCols.size()],
                                                                sc.labels[i].view()};
            selSlot = (i == cur) ? sl : selSlot;
        }
    }
    auto& gn = b.Tree().Node(b.AddNode(body, UiNodeKind::CalendarGrid, 0, UiSizeMode::Fill));
    gn.userData = &sc.calOverlay, gn.i0 = selSlot;
    AddActionStrip(b, body, {"[L/R:Day]", "[Enter:View]", "[n:Add]"});
}

} // namespace

void InitPimView(DesktopShell& shell, std::uint64_t) noexcept
{
    auto& m = shell.EmplaceActiveState<PimViewState>()->model;
    (void)m.AddContact("Alex Node", "@alex", "+1-555-0101");
    (void)m.AddContact("Elena Mesh", "@elena", "+1-555-0142");
    (void)m.AddContact("Dmitry RF", "@dmitry", "+1-555-0188");
    (void)m.AddContact("Ops Relay", "@ops", "+1-555-0199");
    (void)m.AddContact("Home Base", "@base", "+1-555-0110");
    (void)m.AddNote("Field Plan", "Check LoRa antenna SWR on roof mast and log RSSI.", 1U);
    (void)m.AddNote("Antenna SWR", "433MHz dipole 1.2:1; 868MHz whip 1.4:1.", 1U);
    (void)m.AddNote("Frequencies", "EU868 Ch0 868.100 SF7 BW125. Beacon 15m.", 2U);
    (void)m.AddTask("Verify OTA flash", 1U, 1U);
    (void)m.SetTaskCompleted(m.AddTask("Charge spare 18650", 2U, 1U).value_or(0U), true);
    (void)m.AddTask("Calibrate GPS fix", 1U, 2U);
    (void)m.SetTaskCompleted(m.AddTask("Log node battery", 3U, 2U).value_or(0U), true);
    (void)m.AddTask("Pack rain cover", 2U, 3U);
    (void)m.AddEvent(1U, 480U, 60U, "Morning Net Check");
    (void)m.AddEvent(1U, 600U, 30U, "Mesh Sync Check");
    (void)m.AddEvent(1U, 840U, 60U, "Antenna SWR Test");
    (void)m.AddEvent(2U, 720U, 45U, "Relay Firmware Sync");
}

void HandlePimInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t) noexcept
{
    auto* st = sh.ActiveStateAs<PimViewState>();
    if (st == nullptr || ev.key == ShellKey::Back)
    {
        st ? (st->detailOpen ? (st->detailOpen = false, void()) : sh.ReturnHome()) : void();
        return;
    }
    const std::uint8_t t = sh.ActiveSubTab() % 4U;
    ev.key == ShellKey::Tab
        ? (st->detailOpen = false, sh.SetActiveSubTab(static_cast<std::uint8_t>((t + 1U) % 4U)),
           sh.SetActiveCursor(0U))
        : (t == 0U
               ? HandleContacts(sh, *st, ev)
               : (t == 1U ? HandleNotes(sh, *st, ev)
                          : (t == 2U ? HandleTasks(sh, *st, ev) : HandleCalendar(sh, *st, ev))));
}

void BuildPimNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = sh.ActiveStateAs<PimViewState>();
    const std::uint8_t t = sh.ActiveSubTab() % 4U;
    AddTabStrip(b, body, {"Contacts", "Notes", "Tasks", "Cal"}, t, true);
    st ? ((t == 0U) ? BuildContacts(sh, *st, b, body)
                    : ((t == 3U) ? BuildCalendar(sh, *st, b, body)
                                 : BuildNoteTaskRows(sh, *st, b, body, t == 2U)))
       : void();
}

} // namespace gbx::apps::desktop_shell::views
