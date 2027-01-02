// Gearbox6 OS | DesktopShell | Contact cards and PIM rows.
#include "DesktopShellAppSeeds.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/PocketPim/PimNotebookModel.hpp"
#include <algorithm>
namespace gbx::apps::desktop_shell::views
{
namespace
{
using namespace api::graphics::e72;
using namespace api::user_interface::tree;
void AddPimCardRow(UiBuilder& b, NodeId p, std::int16_t h, E72IconId ic, E72IconSize isz,
                   E72FontFace f, std::int32_t div, bool sel, std::string_view t0,
                   std::string_view t1 = {}, std::string_view t2 = {}) noexcept
{
    const NodeId row = b.AddNode(p, UiNodeKind::ListRow, h, UiSizeMode::Fixed);
    auto& rn = b.Tree().Node(row);
    rn.icon = ic, rn.iconSize = isz, rn.font = f, rn.i0 = div, rn.i1 = 1;
    rn.flags |= sel ? kFlagSelected : kFlagNone, b.SetTexts(row, t0, t1, t2);
}
} // namespace

void BuildContactsListNodes(UiBuilder& b, NodeId body, std::span<const std::string_view> names,
                            std::size_t cur, std::string_view search) noexcept
{
    constexpr std::size_t kVis = 5U;
    const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
    const std::size_t first = cur >= kVis ? cur - kVis + 1U : 0U;
    for (std::size_t r = 0U; r < kVis && first + r < names.size(); ++r)
    {
        AddPimCardRow(b, list, 32, E72IconId::Contacts, E72IconSize::S24, E72FontFace::Row17, 1,
                      first + r == cur, names[first + r]);
    }
    if (names.size() > kVis)
    {
        auto& sn = b.Tree().Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 312, 27, 6, 154));
        sn.i0 = 5, sn.i1 = static_cast<std::int32_t>(names.size()),
        sn.i2 = static_cast<std::int32_t>(first);
    }
    b.SetTexts(b.AddNode(body, UiNodeKind::SearchBar, 29, UiSizeMode::Fixed), search,
               "Search contacts...");
}
void BuildContactCardNodes(UiBuilder& b, NodeId body, std::string_view name, std::string_view role,
                           std::span<const std::string_view> vals, std::size_t cur, bool optOpen,
                           std::size_t optCur) noexcept
{
    AddPimCardRow(b, body, 46, E72IconId::Contacts, E72IconSize::S32, E72FontFace::Row17, 0, false,
                  name, "", role);
    for (std::size_t i = 0U; i < std::min<std::size_t>(vals.size(), 5U); ++i)
    {
        AddPimCardRow(b, body, 29, app_seeds::kCardIcons[i], E72IconSize::S24, E72FontFace::Title16,
                      1, i == cur, vals[i], app_seeds::kCardLabels[i]);
    }
    optOpen ? AddPopupOverlay(b, body, app_seeds::kContactOpts, optCur, 3, 164) : void();
}
void BuildContactEditNodes(UiBuilder& b, NodeId body, std::span<const std::string_view> vals,
                           std::size_t foc) noexcept
{
    for (std::size_t i = 0U; i < std::min<std::size_t>(vals.size(), 6U); ++i)
    {
        AddFormRow(b, body, app_seeds::kEditLabels[i], vals[i], app_seeds::kEditLabels[i], i == foc,
                   72, false, 30);
    }
}
void BuildEventDetailNodes(UiBuilder& b, NodeId body, std::span<const std::string_view> vals,
                           std::size_t cur) noexcept
{
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    for (std::size_t i = 0U; i < std::min<std::size_t>(vals.size(), 7U); ++i)
    {
        AddFormRow(b, paper, app_seeds::kEventLabels[i], vals[i], "", i == cur, 74, true, 27);
    }
}

void SeedPimDefaults(pocket_pim::PimNotebookModel& m,
                     std::array<std::array<foundation::StaticString<31U>, 4U>,
                                pocket_pim::PimNotebookModel::kMaxContacts>& meta) noexcept
{
    constexpr std::string_view kN[5]{"Ada Brooks", "Adrian Chen", "Alan Bell", "Alexey Morozov",
                                     "Alina Petrova"};
    constexpr std::string_view kH[5]{"@ada_b", "@adrian_c", "@alan_b", "@alexey_m", "@alina_p"};
    constexpr std::string_view kP[5]{"+7 999 014-81-02", "+7 999 014-81-15", "+7 999 014-81-44",
                                     "+7 999 014-82-10", "+7 999 014-82-77"};
    for (std::size_t i = 0U; i < 5U; ++i)
    {
        (void)m.AddContact(kN[i], kH[i], kP[i]),
            (void)meta[i][0].assign("Gearbox · Radio engineer"),
            (void)meta[i][1].assign("!k3pl94b2"), (void)meta[i][2].assign("alexey@gearbox.local"),
            (void)meta[i][3].assign("Field Ops");
    }
    (void)m.AddNote("Field Plan", "Check LoRa antenna SWR on roof mast.", 1U),
        (void)m.AddNote("Antenna SWR", "433MHz 1.2:1; 868MHz whip 1.4:1.", 1U),
        (void)m.AddNote("Frequencies", "EU868 Ch0 868.100 SF7 BW125.", 2U),
        (void)m.AddNote("Relay Map", "Ridge Gate repeater at 84% battery.", 3U),
        (void)m.AddTask("Print review notes", 1U, 1U), (void)m.AddTask("Send field log", 2U, 2U),
        (void)m.SetTaskCompleted(m.AddTask("Book Studio 2", 1U, 1U).value_or(0U), true),
        (void)m.AddTask("Test spare battery", 2U, 3U), (void)m.AddTask("Update relay map", 3U, 4U),
        (void)m.AddEvent(5U, 570U, 30U, "Relay Check"),
        (void)m.AddEvent(5U, 780U, 90U, "Design Review"),
        (void)m.AddEvent(5U, 1050U, 60U, "Field Sync"),
        (void)m.AddEvent(5U, 1140U, 60U, "Battery Charge");
}

void BuildPimNotesTasksList(UiBuilder& b, NodeId body, const pocket_pim::PimNotebookModel& m,
                            std::size_t cur, bool isT, bool creating,
                            std::string_view draft) noexcept
{
    constexpr std::string_view kDue[4]{"Today", "Tomorrow", "+2d", "+3d"};
    const std::size_t cnt = isT ? m.GetTaskCount() : m.GetNoteCount();
    const NodeId paper = b.AddNode(body, UiNodeKind::Paper, 0, UiSizeMode::Fill);
    for (std::size_t i = cur >= 5U ? cur - 4U : 0U, r = 0U; r < 5U && i < cnt; ++i, ++r)
    {
        const NodeId row = b.AddNode(paper, UiNodeKind::ListRow, 34, UiSizeMode::Fixed);
        auto& rn = b.Tree().Node(row);
        rn.iconSize = E72IconSize::S24, rn.font = E72FontFace::Row17, rn.i0 = rn.i1 = 1;
        rn.flags |= (i == cur) ? kFlagSelected : kFlagDarkBg;
        rn.icon = (isT && (i & 1U)) ? E72IconId::Calendar : E72IconId::Notes;
        const auto tk = m.GetTaskAt(i);
        const auto nt = m.GetNoteAt(i);
        (isT ? bool(tk) : bool(nt))
            ? (rn.flags |= (isT && tk->completed) ? kFlagExpanded : kFlagNone,
               b.SetTexts(row, isT ? tk->title.view() : nt->title.view(),
                          kDue[((isT ? tk->dueDayKey : nt->updatedDayKey) - 1U) % 4U]))
            : void();
    }
    creating
        ? AddSymbianInput(b, body, draft, isT ? "New task title..." : "New note title...", true)
        : void();
}

} // namespace gbx::apps::desktop_shell::views
