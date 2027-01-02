// Gearbox6 OS — drive the real shell, SD port, calendar overlays and standby.
#include "PocketPimPort.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

namespace
{
using namespace gbx::test::pim;
namespace ds = gbx::apps::desktop_shell;
namespace ui = gbx::api::user_interface::tree;
using Key = ds::ShellKey;
using Kind = ui::UiNodeKind;

struct Fixture
{
    ds::DesktopShell shell{};
    ds::DesktopShellLiveContext ctx{};
    Port port{};
    Model saved{};
    std::array<std::uint16_t, ds::DesktopShell::kFramebufferPixels> pixels{};
    std::uint64_t now{1000};

    Fixture() noexcept
    {
        ctx.pimPort = &port;
        shell.BindLiveContext(&ctx);
        shell.SetThemeEffectsEnabled(false);
        ds::LiveWallClockSnapshot clock{};
        clock.synced = true;
        clock.hour = 8;
        shell.SetLiveWallClock(clock);
    }
    void Draw() noexcept
    {
        shell.Tick(++now);
        shell.Render(pixels);
    }
    void Open(std::uint8_t tab) noexcept
    {
        shell.OpenApp(ds::ActiveAppId::PocketPim, ++now);
        shell.SetActiveSubTab(tab);
        Draw();
    }
    void Press(Key key, char ch = 0) noexcept { shell.HandleInput({key, ch, true}, ++now); }
    void Tap(std::int16_t x, std::int16_t y) noexcept
    {
        shell.HandleTouchGesture({gbx::api::input::TouchGestureKind::Tap, x, y, x, y, 0, 0}, ++now);
        Draw();
    }
    void Type(Text value) noexcept
    {
        for (char ch : value)
        {
            Press(Key::Char, ch);
        }
    }
    void Field(Text value) noexcept
    {
        Press(Key::Down);
        Type(value);
    }
    void Option(unsigned index) noexcept
    {
        Press(Key::Menu);
        Draw();
        assert(HasNode(Kind::PopupMenu));
        for (unsigned i = 0; i < index; ++i)
        {
            Press(Key::Down);
        }
        Press(Key::Enter);
    }
    void Replace(Text value) noexcept
    {
        Option(1);
        Type(value);
    }
    void Save() noexcept
    {
        Press(Key::Enter);
        port.Load(saved);
        Draw();
    }
    bool HasNode(Kind kind) const noexcept
    {
        const auto& tree = shell.LastUiTree();
        for (ui::NodeId i = 0; i < tree.NodeCount(); ++i)
        {
            if (tree.Node(i).kind == kind)
            {
                return true;
            }
        }
        return false;
    }
    bool Contains(Text text) const noexcept
    {
        const auto& tree = shell.LastUiTree();
        for (ui::NodeId i = 0; i < tree.NodeCount(); ++i)
        {
            const auto& node = tree.Node(i);
            if (tree.TextOf(node.text0).find(text) != Text::npos ||
                tree.TextOf(node.text1).find(text) != Text::npos)
            {
                return true;
            }
        }
        return false;
    }
    void Event(unsigned mode, Text value) noexcept
    {
        Draw();
        const auto& tree = shell.LastUiTree();
        for (ui::NodeId i = 0; i < tree.NodeCount(); ++i)
        {
            const auto& node = tree.Node(i);
            if (node.kind != Kind::CalendarGrid)
            {
                continue;
            }
            const auto& data = *static_cast<const ui::CalendarOverlayData*>(node.userData);
            assert(data.weekMode == mode);
            if (value.empty())
            {
                assert(data.eventCount == 0);
            }
            else
            {
                assert(data.eventCount && data.events[node.i0].title == value);
            }
            return;
        }
        assert(false);
    }
    void Home(Text text) noexcept
    {
        shell.ReturnHome();
        Draw();
        assert(Contains(text));
    }
};

void EmptyState() noexcept
{
    Fixture f{};
    f.Open(0);
    assert(f.Contains("No contacts") && !f.Contains("Ada Brooks"));
    f.Open(1);
    assert(f.Contains("No notes"));
    f.Open(2);
    assert(f.Contains("No tasks"));
    f.Open(3);
    f.Event(0, {});
    assert(f.Contains("No events"));
    f.ctx.pimPort = nullptr;
    f.Open(0);
    assert(f.Contains("storage unavailable") && !f.Contains("Ada Brooks"));
    f.Open(3);
    assert(f.Contains("storage unavailable") && !f.Contains("Relay Check"));
    f.ctx.pimPort = &f.port;
    f.port.failRead = true;
    f.Press(Key::Enter);
    f.Draw();
    assert(f.Contains("Cannot load"));
    f.port.failRead = false;
    f.Press(Key::Enter);
    f.Event(0, {});
    assert(f.port.WriteFile(Sync::kCalendarPath, "BEGIN:VCALENDAR\n").is_ok());
    f.Open(0);
    f.Type("nFake");
    f.Press(Key::Enter);
    f.Draw();
    assert(f.Contains("Cannot load") && !f.port.cards.exists);
    f.shell.BindLiveContext(nullptr);
    f.Open(0);
    assert(f.Contains("Ada Brooks"));
    f.Open(3);
    f.Press(Key::Left);
    f.Press(Key::Left);
    f.Event(0, "09:30 Relay Check");
    f.port.calendar.exists = false;
    f.shell.BindLiveContext(&f.ctx);
    f.Event(0, {});
}

void Touch() noexcept
{
    Fixture f{};
    f.port.failRead = true;
    f.Open(1);
    assert(f.Contains("Retry"));
    f.port.failRead = false;
    f.Tap(28, 228);
    assert(f.Contains("No notes"));
    f.Tap(28, 228);
    f.Tap(28, 228);
    assert(f.Contains("Title"));
    f.Type("Title");
    f.Tap(154, 58);
    f.Type("Body");
    f.Tap(28, 228);
    f.Tap(28, 228);
    f.port.Load(f.saved);
    assert(f.saved.GetNoteCount() == 1 && f.saved.GetNoteAt(0)->body == "Body");
    f.Open(0);
    f.Tap(85, 202);
    f.Type("n");
    f.Draw();
    assert(f.HasNode(Kind::SearchBar) && !f.HasNode(Kind::InfoRow));
}

void Contacts() noexcept
{
    Fixture f{};
    f.Open(0);
    f.Type("nAva");
    f.Field("123");
    f.Field("ava@example.org");
    f.Field("Evenings");
    f.Save();
    assert(f.saved.GetContactCount() == 1 && f.Contains("Ava"));
    assert(f.saved.GetContactAt(0)->email == "ava@example.org" && !f.port.calendar.exists);
    f.Open(0);
    f.Press(Key::Enter);
    f.Draw();
    assert(f.Contains("Evenings"));
    f.Type("e");
    f.Replace("Ada");
    f.Press(Key::Down);
    f.Replace("+555");
    f.Press(Key::Down);
    f.Replace("ada@example.org");
    f.Press(Key::Down);
    f.Replace("Morning");
    f.Save();
    assert(f.saved.GetContactAt(0)->phone == "+555" && f.saved.GetContactAt(0)->notes == "Morning");
    f.Type("nNina");
    f.Save();
    f.Open(0);
    f.Type("ada");
    f.Press(Key::Enter);
    f.Option(5);
    f.Draw();
    assert(f.Contains("Exported /sd/pim/contacts.vcf"));
    assert(f.port.cards.writes == 4 && f.port.cards.data.find("FN:Nina") != Text::npos);
    assert(f.port.cards.data.find("EMAIL:ada@example.org") != Text::npos);
    f.port.failWrite = true;
    f.Option(5);
    f.Draw();
    assert(f.Contains("export failed") && f.port.cards.writes == 4);
    f.port.failWrite = false;
    f.Option(6);
    f.Save();
    assert(f.saved.GetContactCount() == 1 && f.saved.GetContactAt(0)->name == "Nina");
    f.Open(0);
    f.Press(Key::Enter);
    f.Type("x");
    f.Save();
    assert(!f.saved.GetContactCount() && f.port.cards.data.empty());
}

void Calendar() noexcept
{
    Fixture f{};
    f.Home("No more entries today");
    f.Open(3);
    f.Type("nCheck");
    f.Field("20261227");
    f.Field("09:45");
    f.Field("40");
    f.Field("Work");
    f.Field("Room 3");
    f.Save();
    assert(f.saved.GetEventCount() == 1 && f.saved.GetEventAt(0)->category == "Work");
    assert(f.saved.GetEventAt(0)->notes == "Room 3" &&
           f.saved.GetEventAt(0)->durationMinutes == 40);
    assert(!f.port.cards.exists && !f.port.tasks.exists && !f.port.notes.exists);
    f.Event(0, "09:45 Check");
    f.Tap(110, 152);
    assert(f.Contains("Check") && f.HasNode(Kind::InfoRow));
    f.Tap(280, 228);
    f.Type("w");
    f.Event(1, "09:45 Check");
    f.Tap(138, 110);
    assert(f.Contains("Check") && f.HasNode(Kind::InfoRow));
    f.Tap(280, 228);
    f.Type("m");
    f.Event(3, "09:45 Check");
    f.Tap(142, 148);
    f.Event(3, {});
    f.Tap(162, 148);
    f.Event(3, "09:45 Check");
    f.Tap(200, 51);
    assert(f.HasNode(Kind::InfoRow));
    f.Tap(280, 228);
    f.Type("a");
    f.Event(2, "09:45 Check");
    f.Tap(80, 36);
    assert(f.HasNode(Kind::InfoRow));
    f.Tap(280, 228);
    f.Home("9:45 Check");
    f.Open(3);
    f.Press(Key::Enter);
    f.Type("e");
    f.Replace("Later");
    f.Field("20270103");
    f.Field("1315");
    f.Field("20");
    f.Press(Key::Down);
    f.Replace("Trip");
    f.Press(Key::Down);
    f.Replace("Gate 7");
    f.Save();
    assert(f.saved.GetEventCount() == 1 && f.saved.GetEventAt(0)->dayKey == 20270103);
    assert(f.saved.GetEventAt(0)->notes == "Gate 7" && f.saved.GetEventAt(0)->category == "Trip");
    f.Event(0, "13:15 Later");
    f.Home("3/1 13:15 Later");
    f.Open(3);
    f.Event(0, {});
    f.Type("+m");
    f.Event(3, "13:15 Later");
    f.Type("x");
    f.Save();
    f.Event(3, {});
    assert(!f.saved.GetEventCount());
    f.Home("No more entries today");
}

void NotesTasks() noexcept
{
    Fixture f{};
    for (std::uint8_t tab = 1; tab <= 2; ++tab)
    {
        f.Open(tab);
        f.Type("nTitle");
        f.Field("Body one");
        f.Option(2);
        f.Type("Line two");
        if (tab == 2)
        {
            f.Field("3");
            f.Field("20270101");
        }
        f.Save();
        assert(f.Contains("Title"));
        f.Open(tab);
        if (tab == 2)
        {
            assert(f.saved.GetTaskAt(0)->body == "Body one\nLine two");
            f.Save();
            assert(f.saved.GetTaskAt(0)->completed);
            f.Open(2);
            assert(f.Contains("Done"));
        }
        else
        {
            assert(f.saved.GetNoteAt(0)->body == "Body one\nLine two");
        }
        f.Type("e");
        f.Replace("Revised");
        f.Press(Key::Down);
        f.Replace("Repace");
        f.Press(Key::Left);
        f.Press(Key::Left);
        f.Press(Key::Left);
        f.Type("l");
        f.Save();
        f.Open(tab);
        assert(f.Contains("Revised"));
        if (tab == 1)
        {
            const auto note = f.saved.GetNoteAt(0);
            assert(note->body == "Replace" && note->updatedDayKey == 20261227);
        }
        else
        {
            const auto task = f.saved.GetTaskAt(0);
            assert(task->body == "Replace" && task->priority == 3 && task->dueDayKey == 20270101);
            assert(task->completed);
            f.Save();
            assert(!f.saved.GetTaskAt(0)->completed);
        }
        f.Type("x");
        f.Save();
        assert(!f.saved.GetNoteCount() && !f.saved.GetTaskCount());
    }
}

void Failures() noexcept
{
    Fixture f{};
    f.Open(3);
    f.Type("nInvalid");
    f.Field("20270229");
    f.Press(Key::Enter);
    f.Draw();
    assert(f.Contains("Invalid date") && !f.port.calendar.exists);
    f.Replace("20280229");
    f.Field("24:00");
    f.Press(Key::Enter);
    f.Draw();
    assert(f.Contains("Check time") && !f.port.calendar.exists);
    f.Press(Key::Back);
    f.Open(1);
    f.Type("nFirst");
    f.Field("Before");
    f.Save();
    f.port.failWrite = true;
    f.Type("e");
    f.Press(Key::Down);
    f.Replace("After");
    f.Save();
    assert(f.Contains("Save failed") && f.Contains("After"));
    assert(f.saved.GetNoteAt(0)->body == "Before");
    f.port.failWrite = false;
    f.Save();
    assert(f.saved.GetNoteAt(0)->body == "After");
    f.Type("x");
    f.Press(Key::Back);
    f.Draw();
    assert(f.Contains("First") && f.port.notes.writes == 2);
}
} // namespace

int main()
{
    EmptyState();
    Touch();
    Contacts();
    Calendar();
    NotesTasks();
    Failures();
}
