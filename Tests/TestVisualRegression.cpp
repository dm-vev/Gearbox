// Gearbox6 OS — headless RGB565 regressions for the E72 desktop and application views.
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"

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
using Frame = std::array<std::uint16_t, DesktopShell::kFramebufferPixels>;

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

NodeId Find(const UiTree& tree, K kind)
{
    for (NodeId i = 0; i < tree.NodeCount(); ++i)
    {
        if (tree.Node(i).kind == kind)
            return i;
    }
    return kInvalidNode;
}

void CheckTabs(const UiNode& n)
{
    const auto* tabs = static_cast<const TabStripData*>(n.userData);
    if (!tabs || tabs->count < 2)
        return;
    Check(tabs->active < tabs->count, "tab focus");
    const int w = n.w / tabs->count;
    for (unsigned i = 0; i < tabs->count; ++i)
    {
        if (i == tabs->active)
            continue;
        const int x = n.x + static_cast<int>(i) * w;
        unsigned ink{};
        for (int y = n.y + 3; y < n.y + n.h - 3; ++y)
        {
            for (int col = x + 3; col < x + w - 3; ++col)
            {
                const int green = (g_output.pixels[y * 320 + col] >> 5) & 63;
                ink += detail::PaletteFor(n.theme).isLight ? green < 24 : green > 40;
            }
        }
        Check(ink > 5, "unreadable inactive tab", static_cast<int>(i));
    }
}

void CheckTree(const UiTree& tree, K expected)
{
    unsigned headers{}, bars{};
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
        if (n.kind != K::SoftKeyBar && n.kind != K::Screen)
            Check(n.y + n.h <= 219, "body crosses softkeys", i);
        if (bounded && n.kind == K::TabStrip && !overlay)
            CheckTabs(n);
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
    Check(keys.y + keys.h == 240 && keys.y >= 216, "footer layout");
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
    if (shell.ViewMode() != Mode::TaskSwitcher)
        Check(std::equal(frame.begin(), frame.begin() + 21 * 320, g_chrome.begin()),
              "status overwritten");
    Check(std::equal(frame.begin() + 219 * 320, frame.end(), g_chrome.begin() + 219 * 320),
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
    CheckTree(tree, expected);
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

void CheckDamageBand()
{
    g_chrome.fill(0x1234);
    Rgb565Canvas canvas{g_chrome, 320, 240};
    UiRenderPipeline::RenderRegion(DesktopShell::LastUiTree(), canvas, {104, 85, 48, 32});
    for (int y = 0; y < 240; ++y)
    {
        for (int x = 0; x < 320; ++x)
        {
            const auto i = y * 320 + x;
            const bool dirty = x >= 104 && x < 152 && y >= 85 && y < 117;
            if (g_chrome[i] != (dirty ? g_output.pixels[i] : 0x1234))
                return Check(false, "NES partial repaint escaped clip or differs from full frame");
        }
    }
}

void CheckFileFocus()
{
    const auto& tree = DesktopShell::LastUiTree();
    unsigned selected{};
    for (NodeId i = 0; i < tree.NodeCount(); ++i)
    {
        const auto& row = tree.Node(i);
        if (row.kind != K::ListRow || !(row.flags & kFlagSelected))
            continue;
        ++selected;
        const auto& palette = detail::PaletteFor(row.theme);
        Check(g_output.pixels[row.y * 320 + 100] == palette.rim &&
                  g_output.pixels[(row.y + 1) * 320 + 100] == palette.inner,
              "file focus rim");
    }
    Check(selected == 1, "file selection count");
}

void Apps(DesktopShell& shell)
{
    struct Case
    {
        App app;
        const char* name;
        K widget;
    };
    constexpr Case cases[]{
        {App::MailClient, "Mail", K::MailFilterBar},
        {App::TelegramCommunicator, "Telegram", K::ListRow},
        {App::MeshCommunicator, "Mesh", K::ChatMessage},
        {App::AiAssistant, "AI", K::TextInput},
        {App::RssReader, "RSS", K::ListRow},
        {App::OfflineMaps, "Maps", K::MapViewport},
        {App::MediaPlayer, "Music", K::ListRow},
        {App::BookReader, "Books", K::ListRow},
        {App::PocketPim, "Contacts", K::SearchBar},
        {App::Calculator, "Calculator", K::PixelViewport},
        {App::Clock, "Clock", K::AnalogClock},
        {App::FileManager, "Files", K::ProgressBar},
        {App::Profiles, "Profiles", K::ListRow},
        {App::SecurityVault, "Vault", K::TabStrip},
        {App::Shell, "Shell", K::TerminalPane},
        {App::Terminal, "Terminal", K::PixelViewport},
        {App::NativeGames, "Arcade", K::PixelViewport},
        {App::Roguelike, "Roguelike", K::TerminalPane},
        {App::Emulators, "Emulators", K::PixelViewport},
    };
    static_assert(std::size(cases) == static_cast<unsigned>(App::Clock));
    for (auto c : cases)
    {
        shell.OpenApp(c.app, shell.LastNowMs() + 10);
        Capture(shell, c.name, c.widget);
        Check(shell.CurrentApp() == c.app && shell.ViewMode() == Mode::ActiveApp, "wrong app");
    }
    KeyDown(shell, Key::Tab);
    Capture(shell, "Game Boy", K::PixelViewport);
    KeyDown(shell, Key::Tab);
    Capture(shell, "NES", K::PixelViewport);
    CheckDamageBand();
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
    shell.OpenApp(App::Profiles);
    shell.SetActiveSubTab(1);
    Capture(shell, "Control", K::SettingRow);
    shell.OpenApp(App::Calculator);
    for (char ch : std::string_view{"C1/0="})
        KeyDown(shell, Key::Char, ch);
    Capture(shell, "Divide by zero", K::PixelViewport);
    unsigned ink{};
    for (int y = 177; y <= 192; ++y)
        for (int x = 255; x < 307; ++x)
            ink += g_output.pixels[y * 320 + x] == 0xFFFF;
    Check(ink > 10, "blank calculation error");
    shell.SetActiveSubTab(2);
    Capture(shell, "Converter", K::MusicDeckCard);
    shell.OpenApp(App::FileManager);
    KeyDown(shell, Key::Enter);
    Capture(shell, "Browse", K::ListRow);
    CheckFileFocus();
    shell.OpenApp(App::RssReader);
    KeyDown(shell, Key::Enter);
    Capture(shell, "Article", K::Label);
    shell.OpenApp(App::MailClient);
    KeyDown(shell, Key::Menu);
    Capture(shell, "Mail options", K::PopupMenu);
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
