// Host-only E72 captures. Exercise the same shell input sequence on both revisions.
#include "E72VisualChecks.hpp"
#include "gbx/Applications/PocketPim/PimStorageSync.hpp"
#include <string_view>

namespace
{
using namespace e72_visual;
void Type(std::string_view text)
{
    for (char c : text)
    {
        now += 200;
        shell.HandleInput({ShellKey::Char, c, true}, now);
    }
}

bool verify = false;

void Geometry(std::string_view name)
{
    Rect(K::StatusHeader, 0, 0, 320, 21);
    Check(At(K::SoftKeyBar).y == 219, "softkey origin");
    if (name.starts_with("Calendar"))
    {
        Rect(K::CalendarGrid, 0, 21, 320, 198);
        const auto& grid = At(K::CalendarGrid);
        const auto& data = *static_cast<const CalendarOverlayData*>(grid.userData);
        Check(data.eventCount == 1 && data.events[0].title.ends_with("Design meeting"),
              "storage event");
        if (name == "CalendarDay")
        {
            Check(Pixel(100, 157) == 0x4BF6 && Pixel(100, 172) == 0x4BF6 &&
                      Pixel(100, 173) != 0x4BF6,
                  "half hour block");
        }
        if (name == "CalendarWeek")
        {
            Check(Pixel(150, 60) == 0 && Pixel(154, 60) == 0xFFFF && Pixel(220, 112) == 0x4BF6,
                  "active weekday and event popup");
        }
        if (name == "CalendarAgenda")
        {
            Check(Pixel(120, 80) == 0xEF5D, "agenda paper");
        }
        if (name == "CalendarEvent")
        {
            Check(Pixel(250, 81) == 0xCE59, "month sidebar");
        }
    }
    else if (name.starts_with("Contacts"))
    {
        const int row = name == "Contacts" ? 3 : 2;
        Rect(K::ListRow, 2, 28 + row * 30, 307, 30, row);
        Check(At(K::ListRow, row).flags & kFlagSelected, "contact selection");
        Rect(K::Icon, 262, row == 3 ? 67 : 120, 50, 51);
        Rect(K::SearchBar, 0, 189, 320, 30);
    }
    else if (name == "EmailInbox" || name == "EmailFolders")
    {
        Rect(K::MailFilterBar, 0, 21, 320, 27);
        Rect(K::MailGroupHeader, 0, 48, 311, 23);
        Rect(K::MailItemRow, 0, 71, 311, 46);
        Check(Count(K::MailFilterBar) == (name == "EmailFolders" ? 5 : 1), "folder overlay");
    }
    else if (name == "EmailCompose")
    {
        Rect(K::TextInput, 35, 70, 257, 23, 4);
        Check(Pixel(240, 80) == gbx::api::graphics::ColorRgb565::from_hex(0x06C7CB).raw(),
              "autocomplete color");
    }
    else if (name == "SMS")
    {
        Rect(K::TextInput, 0, 21, 320, 198);
        for (int y = 98; y <= 218; y += 24)
        {
            Check(Pixel(180, y) == 0xFFFF, "writing rule");
        }
    }
}

void Capture(const char* output, const char* name)
{
    Render();
    Check(shell.ViewMode() == ShellViewMode::ActiveApp, name);
    if (verify)
    {
        Geometry(name);
    }
    Dump(output, name);
}

void Open(ActiveAppId id)
{
    now += 1000;
    shell.OpenApp(id, now);
}

struct Schedule final : gbx::apps::pocket_pim::IPimStoragePort
{
    bool useDate{};
    gbx::foundation::Expected<std::size_t> ReadFile(std::string_view path,
                                                    std::span<char> out) noexcept override
    {
        constexpr std::string_view event =
            "BEGIN:VCALENDAR\nBEGIN:VEVENT\nDAY:5\nMIN:600\nDUR:30\nSUMMARY:Design meeting\n"
            "END:VEVENT\nEND:VCALENDAR\n";
        if (!path.ends_with("calendar.ics"))
        {
            return std::size_t{0};
        }
        Check(out.size() >= event.size(), "calendar storage");
        if (useDate)
        {
            constexpr std::string_view dated =
                "BEGIN:VEVENT\nDAY:20091127\nMIN:615\nDUR:30\nSUMMARY:Dated meeting\nEND:VEVENT\n";
            return dated.copy(out.data(), out.size());
        }
        return event.copy(out.data(), out.size());
    }
    gbx::foundation::Status WriteFile(std::string_view, std::string_view) noexcept override
    {
        Check(false, "unexpected VFS write");
        return gbx::foundation::Status::ok();
    }
};

void Calendar(const char* output)
{
    Schedule port;
    DesktopShellLiveContext ctx{};
    ctx.pimPort = &port;
    shell.BindLiveContext(&ctx);
    Open(ActiveAppId::PocketPim);
    shell.SetActiveSubTab(3);
    Key(ShellKey::Up);
    Capture(output, "CalendarDay");
    Type("w");
    Capture(output, "CalendarWeek");
    Type("wa");
    Capture(output, "CalendarAgenda");
    Type("m");
    Capture(output, "CalendarEvent");
    if (verify)
    {
        port.useDate = true;
        Open(ActiveAppId::PocketPim);
        shell.SetActiveSubTab(3);
        Render();
        Check(Pixel(110, 165) == 0x4BF6 && Pixel(110, 164) != 0x4BF6, "dated event at 10:15");
        Key(ShellKey::Right);
        Render();
        Check(Pixel(110, 165) != 0x4BF6, "date change");
    }
    shell.BindLiveContext(nullptr);
}

void Contacts(const char* output)
{
    Open(ActiveAppId::PocketPim);
    Capture(output, "Contacts");
    Type("al");
    Key(ShellKey::Down);
    Key(ShellKey::Down);
    Capture(output, "ContactsFiltered");
}

void Mail(const char* output)
{
    Open(ActiveAppId::MailClient);
    Capture(output, "EmailInbox");
    Type("f");
    Capture(output, "EmailFolders");
    Open(ActiveAppId::MailClient);
    Type("ce");
    Capture(output, "EmailCompose");
    Open(ActiveAppId::MailClient);
    Type("s");
    Key(ShellKey::Tab);
    Type("Meet at the station.");
    Capture(output, "SMS");
    if (verify)
    {
        Key(ShellKey::Back);
        Render();
        Check(Count(K::MailItemRow) > 0, "return to inbox");
        Type("ce");
        Key(ShellKey::Right);
        Render();
        Check(Count(K::TextInput) == 4 &&
                  shell.LastUiTree().TextOf(At(K::TextInput).text0).find('@') !=
                      std::string_view::npos,
              "recipient completion");
    }
}
} // namespace

int main(int argc, char** argv)
{
    Check(argc == 3, "output directory and stage");
    verify = std::string_view(argv[2]) == "after";
    shell.SetThemeEffectsEnabled(false);
    shell.SetBatteryState(100, false);
    Clock(9, 30);
    Calendar(argv[1]);
    Contacts(argv[1]);
    Mail(argv[1]);
    return 0;
}
