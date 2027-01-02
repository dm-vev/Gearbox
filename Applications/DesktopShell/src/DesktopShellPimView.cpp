/* Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
 * Layer:  Layer 4 — World1 Applications | Module: GbxApplications (DesktopShell)
 * File:   DesktopShellPimView.cpp — Calendar, contacts, notes, and tasks views. */
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/PocketPim/PimNotebookModel.hpp"
#include "gbx/Applications/PocketPim/PimStorageSync.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Format.hpp"
#include <algorithm>
#include <array>
#include <span>
namespace gbx::apps::desktop_shell::views
{
using sv = std::string_view;
using sz = std::size_t;
void BuildContactsListNodes(UiBuilder&, NodeId, std::span<const sv>, sz, sv) noexcept;
void BuildContactCardNodes(UiBuilder&, NodeId, sv, sv, std::span<const sv>, sz, bool, sz) noexcept;
void BuildContactEditNodes(UiBuilder&, NodeId, std::span<const sv>, sz) noexcept;
void BuildEventDetailNodes(UiBuilder&, NodeId, std::span<const sv>, sz) noexcept;
void BuildPimNotesTasksList(UiBuilder&, NodeId, const pocket_pim::PimNotebookModel&, sz, bool, bool,
                            sv) noexcept;
void SeedPimDefaults(pocket_pim::PimNotebookModel&,
                     std::array<std::array<foundation::StaticString<31U>, 4U>,
                                pocket_pim::PimNotebookModel::kMaxContacts>&) noexcept;
sv FormatWeekDayDate(const LiveWallClockSnapshot&, std::uint8_t, std::span<char, 28U>) noexcept;
namespace
{
using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using BW = foundation::BufferWriter;
using K = ShellKey;
using u8 = std::uint8_t;
constexpr sz kMaxC = pocket_pim::PimNotebookModel::kMaxContacts;
constexpr sv kDue[4]{"Today", "Tomorrow", "+2d", "+3d"};
constexpr std::uint16_t kCol[4]{0x3C2CU, 0x4BF6U, 0x8315U, 0xCBA4U};
struct PimState
{
    pocket_pim::PimNotebookModel m{};
    std::array<std::array<foundation::StaticString<31U>, 4U>, kMaxC> meta{};
    std::array<char, 4096U> io{};
    std::array<char, 28U> q{};
    std::array<char, 40U> dr{};
    std::array<std::array<char, 36U>, 6U> eb{};
    std::array<sz, 6U> el{};
    sz qL{0U}, dL{0U}, cC{3U}, rC{0U}, oC{0U}, eF{1U}, calC{1U}, evC{0U}, nC{0U}, tC{0U};
    std::uint32_t seq{1U};
    u8 day{4U}, cM{0U};
    bool optO{false}, wk{false}, det{false}, creating{false}, liveMode{false};
};
void SavePim(const DesktopShell& sh, PimState& st) noexcept
{
    auto* c = sh.LiveContext();
    (c && c->pimPort) ? (void)pocket_pim::PimStorageSync::SaveAll(st.m, *c->pimPort, st.io)
                      : void();
}
sz Step(sz c, K k, sz n) noexcept
{
    const sz v = n ? std::min(c, n - 1U) : 0U;
    return !n ? 0U : (k == K::Up ? (v ? v - 1U : n - 1U) : (k == K::Down ? (v + 1U) % n : v));
}
sv FmtHm(std::span<char> d, sv pre, std::uint32_t m, sv suf = {}) noexcept
{
    BW w{d};
    w.write(pre).write(m < 600U ? "0" : "").write_u64(m / 60U).write(m % 60U < 10U ? ":0" : ":");
    return w.write_u64(m % 60U).write(suf.empty() ? "" : " ").write(suf).view();
}
sz FilterC(const PimState& st, std::span<sz> out) noexcept
{
    sz n = 0U;
    const sv q{st.q.data(), st.qL};
    for (sz i = 0U; i < st.m.GetContactCount() && n < out.size(); ++i)
    {
        const auto c = st.m.GetContactAt(i);
        n += (c && (q.empty() || foundation::AsciiText::ContainsIgnoreCase(c->name.view(), q) ||
                    foundation::AsciiText::ContainsIgnoreCase(c->handle.view(), q)))
                 ? (out[n] = i, 1U)
                 : 0U;
    }
    return n;
}

void HandleContacts(DesktopShell& sh, PimState& st, const ShellInputEvent& ev,
                    std::uint64_t nowMs) noexcept
{
    std::array<sz, kMaxC> hits{};
    const sz cnt = FilterC(st, hits), raw = cnt ? hits[std::min(st.cC, cnt - 1U)] : 0U;
    const K k = ev.key;
    const char ch = k == K::Char ? ev.ascii : '\0';
    auto& mt = st.meta[raw < kMaxC ? raw : 0U];
    if (st.cM == 2U)
    {
        auto e = [&](sz i) -> sv { return {st.eb[i].data(), st.el[i]}; };
        if (k == K::Enter)
        {
            auto saved = mt;
            (void)saved[1].assign(e(2)), (void)saved[2].assign(e(3)), (void)saved[3].assign(e(5));
            if (const auto old = st.m.GetContactAt(raw); old.has_value())
            {
                (void)st.m.DeleteContact(old->id),
                    std::shift_left(st.meta.begin() + std::ptrdiff_t(raw), st.meta.end(), 1);
                if (st.m.AddContact(e(0).empty() ? old->name.view() : e(0), e(1), e(4)).has_value())
                {
                    const sz ni = st.m.GetContactCount() - 1U;
                    (ni < kMaxC) ? (st.meta[ni] = saved, void()) : void(), st.cC = ni;
                }
            }
            return st.cM = 1U, SavePim(sh, st);
        }
        return (k == K::Up || k == K::Down)
                   ? (st.eF = Step(st.eF, k, 6U), void())
                   : (void)EditLineInput(st.eb[st.eF].data(), 36U, st.el[st.eF], ev);
    }
    if (st.cM == 1U)
    {
        const auto c = st.m.GetContactAt(raw);
        if (c &&
            ((st.optO && k == K::Enter && st.oC == 4U) || (!st.optO && (ch == 'e' || ch == 'E'))))
        {
            const sv s[6]{c->name.view(), c->handle.view(), mt[1].view(),
                          mt[2].view(),   c->phone.view(),  mt[3].view()};
            for (sz i = 0U; i < 6U; ++i)
            {
                st.el[i] = BW{st.eb[i]}.write(s[i]).size();
            }
            return st.eF = 1U, st.optO = false, st.cM = 2U, void();
        }
        if (st.optO && k == K::Enter)
        {
            using A = ActiveAppId;
            constexpr A kJ[3]{A::TelegramCommunicator, A::MeshCommunicator, A::MailClient};
            st.optO = false;
            auto* it = st.meta.begin() + std::ptrdiff_t(raw);
            return st.oC <= 2U ? sh.OpenApp(kJ[st.oC], nowMs)
                               : ((st.oC == 6U && c)
                                      ? ((void)st.m.DeleteContact(c->id), st.cM = 0U, st.cC = 0U,
                                         std::shift_left(it, st.meta.end(), 1), SavePim(sh, st))
                                      : void());
        }
        const bool op = k == K::Menu || k == K::Enter || ch == 'o' || ch == 'O';
        return st.optO ? (st.oC = Step(st.oC, k, 7U), void())
                       : (op ? (st.optO = true, st.oC = 0U, void())
                             : (st.rC = Step(st.rC, k, 5U), void()));
    }
    EditLineInput(st.q.data(), st.q.size(), st.qL, ev)
        ? (st.cC = 0U, void())
        : ((k == K::Enter && cnt) ? (st.cM = 1U, st.rC = 0U, st.optO = false, void())
                                  : (st.cC = Step(st.cC, k, cnt), sh.SetActiveCursor(st.cC)));
}

void HandleNotesTasks(DesktopShell& sh, PimState& st, const ShellInputEvent& ev, bool isT) noexcept
{
    const sz cnt = isT ? st.m.GetTaskCount() : st.m.GetNoteCount();
    sz& cur = isT ? st.tC : st.nC;
    const sz idx = cnt ? std::min(cur, cnt - 1U) : 0U;
    const K k = ev.key;
    const char ch = k == K::Char ? ev.ascii : '\0';
    if (!isT && st.det)
    {
        const auto n = st.m.GetNoteAt(idx);
        std::array<char, 192U> b{};
        const auto ok = !EditLineInput(st.dr.data(), st.dr.size(), st.dL, ev) && k == K::Enter;
        if (ok && st.dL && n)
        {
            const sv ap =
                BW{b}.write(n->body.view()).write(" ").write({st.dr.data(), st.dL}).view();
            (void)st.m.UpdateNote(n->id, n->title.view(), ap, 1U), st.dL = 0U, SavePim(sh, st);
        }
        return;
    }
    if (st.creating)
    {
        if (!EditLineInput(st.dr.data(), st.dr.size(), st.dL, ev) && k == K::Enter)
        {
            std::array<char, 24U> tb{};
            const sv ttl = st.dL
                               ? sv{st.dr.data(), st.dL}
                               : BW{tb}.write(isT ? "Task #" : "Note #").write_u64(st.seq++).view();
            (void)(isT ? st.m.AddTask(ttl, 1U, 1U) : st.m.AddNote(ttl, "Memo.", 1U));
            cur = (isT ? st.m.GetTaskCount() : st.m.GetNoteCount()) - 1U;
            st.creating = false, st.dL = 0U, SavePim(sh, st), sh.SetActiveCursor(cur);
        }
        return;
    }
    const auto tk = st.m.GetTaskAt(idx);
    if (ch == 'n' || ch == 'N')
    {
        return static_cast<void>((st.creating = true, st.dL = 0U));
    }
    (k == K::Enter && cnt)
        ? (isT ? (tk ? ((void)st.m.SetTaskCompleted(tk->id, !tk->completed), SavePim(sh, st))
                     : void())
               : static_cast<void>(st.det = true))
        : ((isT && (ch == 's' || ch == 'S')) ? (st.m.SortTasksByPriority(), cur = 0U, void())
                                             : static_cast<void>(cur = Step(cur, k, cnt)));
    sh.SetActiveCursor(cur);
}

void HandleCalendar(DesktopShell& sh, PimState& st, const ShellInputEvent& ev) noexcept
{
    std::array<sz, 8U> hits{};
    const sz cnt = st.m.QueryEventsForDay(st.day + 1U, hits);
    const K k = ev.key;
    const bool lr = k == K::Left || k == K::Right,
               w = k == K::Char && (ev.ascii == 'w' || ev.ascii == 'W');
    st.det ? (k == K::Enter ? (st.det = false, void()) : (st.evC = Step(st.evC, k, 7U), void()))
           : (lr ? (st.day = u8((st.day + (k == K::Left ? 6U : 1U)) % 7U), st.calC = 0U, void())
                 : (w ? (st.wk = !st.wk, void())
                      : (k == K::Enter
                             ? (st.wk ? (st.wk = false, void())
                                      : (cnt ? (st.det = true, st.evC = 0U, void()) : void()))
                             : (st.calC = Step(st.calC, k, cnt ? cnt : 1U),
                                sh.SetActiveCursor(st.calC)))));
}

void BuildContacts(const PimState& st, UiBuilder& b, NodeId body) noexcept
{
    std::array<sz, kMaxC> hits{};
    const sz cnt = FilterC(st, hits), cur = cnt ? std::min(st.cC, cnt - 1U) : 0U;
    if (st.cM == 2U)
    {
        auto e = [&](sz i) -> sv { return {st.eb[i].data(), st.el[i]}; };
        const sv vs[6]{e(0), e(1), e(2), e(3), e(4), e(5)};
        return BuildContactEditNodes(b, body, vs, st.eF);
    }
    if (st.cM == 1U && cnt)
    {
        const auto c = st.m.GetContactAt(hits[cur]);
        const auto& mt = st.meta[hits[cur] < kMaxC ? hits[cur] : 0U];
        const sv vs[5]{c ? c->handle.view() : "", mt[1].view(), mt[2].view(),
                       c ? c->phone.view() : "", mt[3].view()};
        return c ? BuildContactCardNodes(b, body, c->name.view(), mt[0].view(), vs, st.rC, st.optO,
                                         st.oC)
                 : void();
    }
    auto& sc = SharedScratch();
    const sz n = std::min<sz>(cnt, sc.lines.size());
    for (sz i = 0U; i < n; ++i)
    {
        const auto c = st.m.GetContactAt(hits[i]);
        c ? ((void)sc.lines[i].assign(c->name.view()), sc.lineViews[i] = sc.lines[i].view(), void())
          : void();
    }
    BuildContactsListNodes(b, body, {sc.lineViews.data(), n}, cur, {st.q.data(), st.qL});
}

void BuildNotesTasks(const PimState& st, UiBuilder& b, NodeId body, bool isT) noexcept
{
    const sz cnt = isT ? st.m.GetTaskCount() : st.m.GetNoteCount(),
             cur = cnt ? std::min(isT ? st.tC : st.nC, cnt - 1U) : 0U;
    if (!isT && st.det && cnt)
    {
        const auto n = st.m.GetNoteAt(cur);
        return (n ? AddDetailPaper(b, body, n->title.view(), kDue[(n->updatedDayKey - 1U) % 4U],
                                   n->body.view())
                  : void()),
               AddSymbianInput(b, body, {st.dr.data(), st.dL}, "Type to append...", true);
    }
    BuildPimNotesTasksList(b, body, st.m, cur, isT, st.creating, {st.dr.data(), st.dL});
}

void BuildCalendar(const DesktopShell& sh, const PimState& st, UiBuilder& b, NodeId body) noexcept
{
    std::array<sz, 8U> hits{};
    const sz cnt = st.m.QueryEventsForDay(st.day + 1U, hits),
             cur = cnt ? std::min(st.calC, cnt - 1U) : 0U;
    std::array<char, 28U> db{};
    const sv dayText = FormatWeekDayDate(sh.LiveClock(), st.day % 7U, db);
    if (st.det && cnt)
    {
        const auto ev = st.m.GetEventAt(hits[cur]);
        std::array<char, 36U> pfx{}, sb{}, eb{}, durB{};
        const sv p = BW{pfx}.write(dayText).write(", ").view();
        const sv vs[7]{ev ? ev->title.view() : "",
                       FmtHm(sb, p, ev ? ev->startMinute : 0U),
                       FmtHm(eb, p, ev ? ev->startMinute + ev->durationMinutes : 0U),
                       "Local",
                       "On",
                       "Once",
                       ev ? BW{durB}.write_u64(ev->durationMinutes).write(" min").view() : sv{"0"}};
        return BuildEventDetailNodes(b, body, vs, st.evC);
    }
    auto& sc = SharedScratch();
    auto& ov = sc.calOverlay;
    (void)sc.labels[7U].assign(dayText);
    ov = {.dayLabel = sc.labels[7U].view(), .weekMode = u8(st.wk ? 1U : 0U), .activeDay = st.day};
    std::array<char, 52U> tb{};
    const sz lim =
        st.wk ? std::min<sz>(st.m.GetEventCount(), ov.events.size()) : std::min<sz>(cnt, 4U);
    for (sz i = 0U; i < lim; ++i)
    {
        if (const auto ev = st.m.GetEventAt(st.wk ? i : hits[i]))
        {
            auto& o = ov.events[ov.eventCount++];
            st.wk ? (o = {u8(std::min<std::uint16_t>(ev->startMinute / 240U, 5U)),
                          1U,
                          kCol[i % 4U],
                          {},
                          ev->dayKey ? u8((ev->dayKey - 1U) % 7U) : u8(0U)},
                     void())
                  : ((void)sc.lines[i].assign(FmtHm(tb, {}, ev->startMinute, ev->title.view())),
                     o = {u8(i), 1U, kCol[i % 4U], sc.lines[i].view(), st.day}, void());
        }
    }
    auto& gn = b.Tree().Node(b.AddNode(body, UiNodeKind::CalendarGrid, 0, UiSizeMode::Fill));
    gn.userData = &ov, gn.i0 = static_cast<std::int32_t>(cur);
}
} // namespace

void InitPimView(DesktopShell& sh, std::uint64_t) noexcept
{
    auto* st = sh.EmplaceActiveState<PimState>();
    auto* c = sh.LiveContext();
    st->liveMode = c && (c->pimPort || c->pim), st->day = u8((sh.LiveClock().weekday + 6U) % 7U);
    (c && c->pimPort) ? (void)pocket_pim::PimStorageSync::LoadAll(st->m, *c->pimPort, st->io)
                      : SeedPimDefaults(st->m, st->meta);
}
void HandlePimInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t nowMs) noexcept
{
    auto* st = sh.ActiveStateAs<PimState>();
    const u8 t = sh.ActiveSubTab() % 4U;
    return !st || ev.key == K::Back
               ? (!st ? void()
                      : (st->creating ? static_cast<void>((st->creating = false, st->dL = 0U))
                                      : (t == 0U && st->optO
                                             ? static_cast<void>(st->optO = false)
                                             : (t == 0U && st->cM
                                                    ? static_cast<void>(--st->cM)
                                                    : (st->det ? static_cast<void>(st->det = false)
                                                               : sh.ReturnHome())))))
           : ev.key == K::Tab
               ? (st->det = st->optO = st->creating = false,
                  (st->wk = (t == 3U && !st->wk)) ? void() : sh.SetActiveSubTab(u8("\3\2\0\1"[t])))
               : (t == 0U ? HandleContacts(sh, *st, ev, nowMs)
                          : (t == 3U ? HandleCalendar(sh, *st, ev)
                                     : HandleNotesTasks(sh, *st, ev, t == 2U)));
}
void BuildPimNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const auto* st = sh.ActiveStateAs<PimState>();
    const u8 t = sh.ActiveSubTab() % 4U;
    const sz ti = t == 3U ? sz(st ? st->wk : false) : sz(t + 1U);
    return (!st || t == 0U)
               ? (st ? BuildContacts(*st, b, body) : void())
               : ((t == 3U && st->det)
                      ? void()
                      : AddTabStrip(b, body, {"Day", "Week", "Notes", "Tasks"}, ti, true),
                  t == 3U ? BuildCalendar(sh, *st, b, body)
                          : BuildNotesTasks(*st, b, body, t == 2U));
}
} // namespace gbx::apps::desktop_shell::views
