// Gearbox6 OS — headless RGB565 regressions for the E72 desktop and application views.
#include "E72AppPixels.hpp"
#include "Stage4LiveTestHarness.hpp"

#include <algorithm>
#include <array>
#include <cstdio>

namespace
{
using namespace gbx::apps::desktop_shell;
using namespace gbx::api::user_interface::tree;
using namespace gbx::api::graphics::e72;
using gbx::api::graphics::Rgb565Canvas;
using App = ActiveAppId;
using K = UiNodeKind;
using Key = ShellKey;
using Mode = ShellViewMode;
using e72_pixels::Find;
using e72_pixels::Frame;
using e72_pixels::Ink;

struct GuardedFrame
{
    std::uint32_t before{0x12345678};
    Frame pixels{};
    std::uint32_t after{0x76543210};
};

GuardedFrame g_output{};
Frame g_wallpaper{}, g_chrome{};
unsigned g_failures{}, g_frames{};
const char* g_screen{};
unsigned g_theme{}, g_locale{};

void Check(bool ok, const char* reason, int node = -1)
{
    if (!ok)
    {
        ++g_failures;
        std::fprintf(stderr, "%s theme=%u locale=%u node=%d %s\n", g_screen, g_theme, g_locale,
                     node, reason);
    }
}

void KeyDown(DesktopShell& shell, Key key, char ch = '\0')
{
    shell.HandleInput({key, ch, true}, shell.LastNowMs() + 1);
}

void CheckTree(const UiTree& tree, K expected, bool app)
{
    unsigned headers{}, bars{};
    const NodeId header = Find(tree, K::StatusHeader), bar = Find(tree, K::SoftKeyBar);
    const int top = app && header != kInvalidNode ? tree.Node(header).h : 0;
    const int bottom = app && bar != kInvalidNode ? tree.Node(bar).y : 219;
    const bool overlay = Find(tree, K::PopupMenu) != kInvalidNode;
    for (NodeId i = 0; i < tree.NodeCount(); ++i)
    {
        const auto& n = tree.Node(i);
        headers += n.kind == K::StatusHeader;
        bars += n.kind == K::SoftKeyBar;
        Check(static_cast<unsigned>(n.theme) == g_theme, "stale theme", i);
        const bool bounded =
            n.x >= 0 && n.y >= 0 && n.w >= 0 && n.h >= 0 && n.x + n.w <= 320 && n.y + n.h <= 240;
        Check(bounded, "outside screen", i);
        if (n.kind != K::SoftKeyBar && n.kind != K::Screen && n.kind != K::StatusHeader)
            Check(n.y >= top && n.y + n.h <= bottom, "body crosses chrome", i);
        if (bounded && n.kind == K::TabStrip && !overlay)
            Check(e72_pixels::ReadableTabs(n, g_output.pixels), "tab focus or ink", i);
        if (n.kind == K::SelectionCard)
            Check(n.alpha == 255 && n.w > 6 && n.h > 6, "hidden settled focus", i);
        if (n.kind == K::PopupMenu)
            Check(n.alpha && n.i0 > n.i1 && n.i1 >= 0 && n.userData, "empty popup", i);
    }
    Check(headers == 1 && bars == 1, "chrome count");
    Check(Find(tree, expected) != kInvalidNode, "missing view widget");
}

// Repaint just the two chrome nodes over the wallpaper. A body callback that writes
// through the canvas clip (for example a full-frame emulator blit) must fail here.
void CheckChrome(const UiTree& tree, const DesktopShell& shell)
{
    const NodeId header = Find(tree, K::StatusHeader), bar = Find(tree, K::SoftKeyBar);
    if (header == kInvalidNode || bar == kInvalidNode)
        return;
    const auto& keys = tree.Node(bar);
    const bool app = shell.ViewMode() == Mode::ActiveApp;
    const auto& status = tree.Node(header);
    Check(status.y == 0 && status.h >= 21 && status.h <= 24, "header layout");
    Check(keys.y + keys.h == 240 && (keys.y == 216 || keys.y == 219), "footer layout");
    if (app)
        Check((status.h == 21 && keys.y == 219) || (status.h == 24 && keys.y == 216),
              "app chrome geometry");
    if (keys.y < 216 || keys.y > 219 || status.h < 21 || status.h > 24)
        return;
    Check(!tree.TextOf(keys.text0).empty() && !tree.TextOf(keys.text2).empty(), "empty keys");
    if (Find(tree, K::PopupMenu) != kInvalidNode)
        Check(tree.TextOf(keys.text0) == shell.Tr("Select", "Выбрать") &&
                  tree.TextOf(keys.text2) == shell.Tr("Cancel", "Отмена"),
              "popup keys");
    UiTree chrome = tree;
    chrome.Node(chrome.Root()).firstChild = header;
    chrome.Node(header).nextSibling = bar;
    chrome.Node(bar).nextSibling = kInvalidNode;
    Rgb565Canvas canvas{g_chrome, 320, 240};
    UiRenderPipeline::Render(chrome, canvas);
    const auto& frame = g_output.pixels;
    const int top = app ? status.h : 21;
    const int bottom = app ? keys.y : 219;
    if (shell.ViewMode() != Mode::TaskSwitcher)
        Check(std::equal(frame.begin(), frame.begin() + top * 320, g_chrome.begin()),
              "status overwritten");
    Check(std::equal(frame.begin() + bottom * 320, frame.end(), g_chrome.begin() + bottom * 320),
          "softkeys overwritten");
    for (int x : {2, 250})
    {
        unsigned edges{};
        for (int y = 222; y < 240; ++y)
            for (int i = x; i < x + 67; ++i)
                edges += frame[y * 320 + i] != frame[y * 320 + i + 1];
        Check(edges > 25, "missing softkey ink");
    }
}

void Capture(DesktopShell& shell, const char* screen, K expected)
{
    g_screen = screen;
    ++g_frames;
    shell.MarkDirty();
    shell.Render(g_output.pixels);
    Check(g_output.before == 0x12345678 && g_output.after == 0x76543210, "frame overrun");
    const auto& tree = shell.LastUiTree();
    CheckTree(tree, expected, shell.ViewMode() == Mode::ActiveApp);
    CheckChrome(tree, shell);
    unsigned changes{}, edges{};
    for (unsigned y = 46; y < 214; ++y)
    {
        for (unsigned x = 1; x < 319; ++x)
        {
            const auto p = y * 320 + x;
            changes += g_output.pixels[p] != g_wallpaper[p];
            edges += g_output.pixels[p] != g_output.pixels[p - 1];
        }
    }
    Check(changes > 100 && edges > 50, "empty content area");
}

void Damage(gbx::api::graphics::Rectangle band)
{
    Check(e72_pixels::MatchesDamage(DesktopShell::LastUiTree(), g_output.pixels, g_chrome, band),
          "partial repaint escaped clip or differs from full frame");
}

void Focus(K kind, int index = -1)
{
    const auto& tree = DesktopShell::LastUiTree();
    Check(e72_pixels::HasFocus(tree, g_output.pixels, kind, index),
          "missing or misplaced focus rim");
    if (kind == K::ProgressBar)
        Check(e72_pixels::StorageLabels(tree, g_output.pixels), "unreadable storage labels");
}

void Bounds(std::initializer_list<K> kinds)
{
    const auto& tree = DesktopShell::LastUiTree();
    for (NodeId i = 0; i < tree.NodeCount(); ++i)
    {
        const auto& n = tree.Node(i);
        if (std::find(kinds.begin(), kinds.end(), n.kind) != kinds.end())
            Check(e72_pixels::Contained(tree, i, g_chrome), "paint escaped widget", i);
    }
}

void Apps(DesktopShell& shell)
{
    struct Case
    {
        App app;
        const char* name;
        K widget;
        std::array<K, 3> tabs{};
    };
    constexpr Case cases[]{
        {App::MailClient,
         "Mail",
         K::MailFilterBar,
         {K::MailItemRow, K::MailItemRow, K::MailItemRow}},
        {App::TelegramCommunicator, "Telegram", K::ListRow, {K::ListRow, K::ListRow}},
        {App::MeshCommunicator, "Mesh", K::ChatMessage},
        {App::AiAssistant, "AI", K::TextInput, {K::ListRow, K::ListRow}},
        {App::RssReader, "RSS", K::ListRow, {K::ListRow, K::ListRow}},
        {App::OfflineMaps, "Maps", K::MapViewport, {K::MapViewport, K::ListRow, K::MapViewport}},
        {App::MediaPlayer,
         "Music",
         K::ListRow,
         {K::MusicDeckCard, K::MusicDeckCard, K::MusicDeckCard}},
        {App::BookReader, "Books", K::ListRow, {K::Label, K::Label, K::ListRow}},
        {App::PocketPim, "Contacts", K::SearchBar},
        {App::Calculator, "Calculator", K::PixelViewport, {K::InfoRow}},
        {App::Clock, "Clock", K::AnalogClock, {K::ListRow, K::ListRow, K::KeypadGrid}},
        {App::FileManager, "Files", K::ProgressBar, {K::ListRow, K::InfoRow, K::ProgressBar}},
        {App::Profiles, "Profiles", K::ListRow, {K::SettingRow, K::InfoRow, K::ListRow}},
        {App::SecurityVault, "Vault", K::TabStrip, {K::InfoRow, K::SettingRow}},
        {App::Shell, "Shell", K::TerminalPane, {K::TerminalPane, K::TerminalPane}},
        {App::Terminal, "Terminal", K::PixelViewport, {K::TerminalPane, K::TerminalPane}},
        {App::NativeGames, "Arcade", K::PixelViewport, {K::PixelViewport}},
        {App::Roguelike, "Roguelike", K::TerminalPane},
        {App::Emulators, "Emulators", K::PixelViewport},
    };
    static_assert(std::size(cases) == static_cast<unsigned>(App::Clock));
    for (auto c : cases)
    {
        shell.OpenApp(c.app, shell.LastNowMs() + 10);
        Capture(shell, c.name, c.widget);
        Check(shell.CurrentApp() == c.app && shell.ViewMode() == Mode::ActiveApp, "wrong app");
        if (c.app == App::AiAssistant)
        {
            Bounds({K::Label, K::ChatMessage});
            Check(Ink(g_output.pixels, {2, 52, 8, 8}, 0x76E6) > 8, "AI connection indicator");
            Damage({2, 52, 8, 8});
        }
        for (const auto widget : c.tabs)
        {
            if (widget == K::Screen)
                break;
            const Frame previous = g_output.pixels;
            KeyDown(shell, Key::Tab);
            Capture(shell, c.name, widget);
            Check(!std::equal(previous.begin() + 46 * 320, previous.begin() + 214 * 320,
                              g_output.pixels.begin() + 46 * 320),
                  "unchanged tab body");
            if (widget == K::ListRow || widget == K::SettingRow || widget == K::MailItemRow)
                Focus(widget);
        }
        if (c.app == App::FileManager)
        {
            Focus(K::ProgressBar, 1);
            KeyDown(shell, Key::Up);
            Capture(shell, "Flash focus", K::ProgressBar);
            Focus(K::ProgressBar, 0);
            Damage({4, 54, 312, 100});
        }
    }
    KeyDown(shell, Key::Tab);
    Capture(shell, "Game Boy", K::PixelViewport);
    KeyDown(shell, Key::Tab);
    Capture(shell, "NES", K::PixelViewport);
    Damage({104, 85, 48, 32});
    Check(shell.ActiveEmulatorCore() == 2, "NES not active");
    KeyDown(shell, Key::Tab);
    Capture(shell, "Story", K::PixelViewport);
}

void MoreViews(DesktopShell& shell)
{
    shell.OpenApp(App::PocketPim);
    shell.SetActiveSubTab(1);
    Capture(shell, "Notes", K::ListRow);
    shell.SetActiveSubTab(2);
    Capture(shell, "Tasks", K::ListRow);
    shell.SetActiveSubTab(3);
    Capture(shell, "Calendar", K::CalendarGrid);
    shell.OpenApp(App::MeshCommunicator);
    KeyDown(shell, Key::Right);
    Capture(shell, "Mesh nodes", K::ListRow);
    Focus(K::ListRow, 0);
    KeyDown(shell, Key::Right);
    Capture(shell, "Mesh radio", K::SettingRow);
    Focus(K::SettingRow, 0);
    shell.OpenApp(App::Calculator);
    for (char ch : std::string_view{"C1/0="})
        KeyDown(shell, Key::Char, ch);
    Capture(shell, "Divide by zero", K::PixelViewport);
    Check(Ink(g_output.pixels, {255, 177, 52, 16}, 0xFFFF) > 10, "blank calculation error");
    shell.SetActiveSubTab(2);
    Capture(shell, "Converter", K::MusicDeckCard);
    shell.OpenApp(App::FileManager);
    KeyDown(shell, Key::Enter);
    Capture(shell, "Browse", K::ListRow);
    Focus(K::ListRow, 3);
    KeyDown(shell, Key::Down);
    KeyDown(shell, Key::Down);
    Capture(shell, "Last file", K::ListRow);
    Focus(K::ListRow, 4);
    KeyDown(shell, Key::Down);
    Capture(shell, "First file", K::ListRow);
    Focus(K::ListRow, 0);
    shell.OpenApp(App::RssReader);
    KeyDown(shell, Key::Enter);
    Capture(shell, "Article", K::Label);
    Bounds({K::Label});
    Check(e72_pixels::ReaderText(shell.LastUiTree(), g_output.pixels, g_chrome), "RSS glyphs");
    KeyDown(shell, Key::Down);
    Capture(shell, "Scrolled article", K::Label);
    Bounds({K::Label});
    Check(e72_pixels::ReaderText(shell.LastUiTree(), g_output.pixels, g_chrome), "RSS glyphs");
    Damage({0, 132, 320, 2});
    shell.OpenApp(App::MailClient);
    KeyDown(shell, Key::Menu);
    Capture(shell, "Mail options", K::PopupMenu);
}

void MailViews(DesktopShell& shell)
{
    shell.OpenApp(App::MailClient);
    KeyDown(shell, Key::Down);
    Capture(shell, "Inbox selection", K::MailItemRow);
    Focus(K::MailItemRow, 1);
    Bounds({K::MailFilterBar, K::MailItemRow, K::Scrollbar});
    Damage({318, 49, 2, 169});
    KeyDown(shell, Key::Enter);
    Capture(shell, "Mail reader", K::Label);
    Bounds({K::Label, K::InfoRow});
    Check(e72_pixels::ReaderText(shell.LastUiTree(), g_output.pixels, g_chrome), "mail glyphs");
    Damage({0, 141, 320, 2});
    KeyDown(shell, Key::Back);
    KeyDown(shell, Key::Char, 'c');
    Capture(shell, "Compose", K::TextInput);
    Bounds({K::TextInput});
    Damage({0, 68, 320, 2});
    KeyDown(shell, Key::Char, 'e');
    Capture(shell, "Autocomplete", K::TextInput);
    Bounds({K::TextInput});
    Check(Ink(g_output.pixels, {35, 70, 257, 23},
              gbx::api::graphics::ColorRgb565::from_hex(0x06C7CB).raw()) > 500,
          "suggestion focus");
    shell.ReturnHome();
    shell.OpenApp(App::MailClient);
    KeyDown(shell, Key::Char, 's');
    KeyDown(shell, Key::Tab);
    KeyDown(shell, Key::Char, 'g');
    Capture(shell, "SMS", K::TextInput);
    const auto& palette = detail::PaletteFor(shell.E72Theme());
    Check(Ink(g_output.pixels, {3, 218, 304, 1}, palette.ink) == 304, "last SMS rule");
    Check(e72_pixels::SmsIcon(g_output.pixels, g_wallpaper, g_chrome), "SMS header icon");
    Damage({28, 0, 32, 22});
}

void EmptyViews(DesktopShell& shell)
{
    shell.OpenApp(App::TelegramCommunicator);
    for (char ch : std::string_view{"/zzzzzz"})
        KeyDown(shell, Key::Char, ch);
    for (int i = 0; i < 2; ++i)
    {
        Capture(shell, i ? "In chat" : "Global", K::SearchBar);
        Check(Ink(g_output.pixels, {20, 46, 280, 144}, 0) > 20, "missing search feedback");
        KeyDown(shell, Key::Tab);
    }
    shell.ReturnHome();
    gbx::test::stage4::MemFs fs{};
    Check(fs.Put("/sd", {}, true).is_ok(), "empty volume");
    gbx::test::stage4::FakeFmPort port{fs};
    gbx::apps::file_manager::FileBrowserLiveVfs files{port};
    gbx::test::stage4::AllServicePorts ports{};
    gbx::apps::mesh_communicator::MeshChatController mesh{};
    gbx::apps::mesh_communicator::MeshLiveBinding radio{mesh, ports};
    DesktopShellLiveContext live{};
    live.files = &files;
    live.mesh = &radio;
    shell.BindLiveContext(&live);
    shell.OpenApp(App::FileManager);
    Capture(shell, "Empty directory", K::Label);
    const auto& palette = detail::PaletteFor(shell.E72Theme());
    Check(Ink(g_output.pixels, {20, 46, 280, 48}, palette.ink) > 20, "missing empty folder ink");
    shell.OpenApp(App::MeshCommunicator);
    Capture(shell, "Live mesh", K::InfoRow);
    Check(Ink(g_output.pixels, {8, 24, 100, 22}, palette.dots) > 20 &&
              Ink(g_output.pixels, {120, 24, 194, 22}, palette.ink) > 20,
          "mesh contrast");
    shell.ReturnHome();
    shell.BindLiveContext(nullptr);
}

void MatrixEntry()
{
    DesktopShell shell{};
    shell.SetThemeEffectsEnabled(false);
    shell.SetE72Theme(static_cast<E72ThemeId>(g_theme));
    shell.SetLocale(g_locale ? DesktopShell::Locale::Russian : DesktopShell::Locale::English);
    Rgb565Canvas bg{g_wallpaper, 320, 240};
    detail::DrawWallpaper(bg, shell.E72Theme());
    shell.ReturnHome();
    Capture(shell, "Home", K::SelectionCard);
    KeyDown(shell, Key::Down);
    Capture(shell, "Standby rows", K::StandbyRow);
    KeyDown(shell, Key::Menu);
    Capture(shell, "Menu", K::MenuGridItem);
    KeyDown(shell, Key::Char, ' ');
    Capture(shell, "Options", K::PopupMenu);
    KeyDown(shell, Key::Back);
    KeyDown(shell, Key::Tab);
    Capture(shell, "Menu list", K::ListRow);
    KeyDown(shell, Key::Tab);
    for (unsigned i = 0; i < 12 && shell.HomeSelection() != 9; ++i)
        KeyDown(shell, Key::Right);
    KeyDown(shell, Key::Enter);
    Capture(shell, "Settings", K::SettingRow);
    shell.ReturnHome();
    KeyDown(shell, Key::Char, 'a');
    Capture(shell, "Search", K::SearchBar);
    Apps(shell);
    MoreViews(shell);
    MailViews(shell);
    EmptyViews(shell);
    shell.ReturnHome();
    KeyDown(shell, Key::Back);
    Capture(shell, "Switcher", K::TaskCarousel);
    shell.ReturnHome();
    shell.OpenPowerMenu(shell.LastNowMs());
    Capture(shell, "Power", K::PopupMenu);
    shell.ReturnHome();
    shell.SetPocketGuardEnabled(false);
    shell.LockScreen(shell.LastNowMs());
    Capture(shell, "Lock", K::ListRow);
    shell.SetPocketGuardEnabled(true);
    shell.LockScreen(shell.LastNowMs());
    Capture(shell, "Guard", K::ProgressBar);
    shell.StartOobe(shell.LastNowMs());
    shell.SetLocale(g_locale ? DesktopShell::Locale::Russian : DesktopShell::Locale::English);
    Capture(shell, "OOBE", K::ProgressBar);
}
} // namespace

int main()
{
    for (g_theme = 0; g_theme < 3; ++g_theme)
        for (g_locale = 0; g_locale < 2; ++g_locale)
            MatrixEntry();
    std::printf("E72 visual regression %u frames, %u failures\n", g_frames, g_failures);
    return g_failures ? 1 : 0;
}
