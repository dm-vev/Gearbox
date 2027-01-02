// Gearbox6 OS — shell interaction regressions with synthetic fixtures.
#include "Stage4LiveTestHarness.hpp"
#include "gbx/Api/UserInterface/UiGestureRouter.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include <array>
#include <cstdio>
namespace
{
using namespace gbx::apps::desktop_shell;
using namespace gbx::api::user_interface::tree;
using A = ActiveAppId;
using V = ShellViewMode;
using K = ShellKey;
using G = gbx::api::input::TouchGestureKind;
DesktopShell sh{};
std::array<std::uint16_t, DesktopShell::kFramebufferPixels> fb{};
std::uint64_t now = 1000;
int failures{};
void Check(bool ok, const char* test) noexcept
{
    if (!ok)
    {
        std::fprintf(stderr, "FAIL %s\n", test);
        ++failures;
    }
}
void Frame() noexcept
{
    sh.Tick(++now);
    sh.Render(fb);
}
void Key(K key, char c = 0) noexcept
{
    sh.HandleInput({key, c, true}, ++now);
    Frame();
}
void Tap(int x, int y) noexcept
{
    const auto px = static_cast<std::int16_t>(x), py = static_cast<std::int16_t>(y);
    sh.HandleTouchGesture({G::Tap, px, py, px, py, 0, 0}, ++now);
    Frame();
}
void Open(A app) noexcept
{
    sh.OpenApp(app, ++now);
    Frame();
}
const UiNode* Node(UiNodeKind kind, std::size_t skip = 0) noexcept
{
    const auto& tree = DesktopShell::LastUiTree();
    for (std::size_t i = 0; i < tree.NodeCount(); ++i)
    {
        const auto& n = tree.Node(static_cast<NodeId>(i));
        if (n.kind == kind && !skip--)
            return &n;
    }
    return nullptr;
}
void Home() noexcept
{
    sh.ReturnHome();
    sh.SetHomeMode(e72_ui::E72HomeMode::Business, now);
    Frame();
}
void RssReader() noexcept
{
    Open(A::RssReader);
    sh.HandleInput({K::Enter, 0, true}, ++now);
    Key(K::Down);
    const auto* bar = Node(UiNodeKind::Scrollbar);
    Check(bar && bar->i0 == 7 && bar->i2 == 1, "RSS accepts Down before the first reader frame");
    for (unsigned i = 0; i < 16; ++i)
        sh.HandleInput({K::Down, 0, true}, ++now);
    Frame();
    bar = Node(UiNodeKind::Scrollbar);
    Check(bar && bar->i2 > 0 && bar->i2 + bar->i0 == bar->i1, "RSS stops at the last full page");
    const auto last = bar ? bar->i2 : 0;
    Key(K::Up);
    bar = Node(UiNodeKind::Scrollbar);
    Check(bar && bar->i2 == last - 1, "RSS scrolls back immediately after repeated Down");
}
void Destinations() noexcept
{
    struct Target
    {
        int x, y;
        A app;
        unsigned tab;
    };
    constexpr Target cases[] = {{30, 50, A::Clock, 0},       {90, 40, A::MailClient, 0},
                                {128, 40, A::Clock, 0},      {170, 40, A::OfflineMaps, 0},
                                {205, 40, A::PocketPim, 1},  {245, 40, A::RssReader, 0},
                                {125, 72, A::MailClient, 0}, {125, 95, A::MailClient, 0},
                                {125, 118, A::PocketPim, 3}, {125, 140, A::MeshCommunicator, 0},
                                {250, 201, A::MailClient, 0}};
    for (const auto& t : cases)
    {
        Home();
        Tap(t.x, t.y);
        Check(sh.CurrentApp() == t.app && sh.ActiveSubTab() == t.tab, "Home destination");
    }
    Home();
    Tap(100, 165);
    Check(sh.IsOobeActive(), "WLAN setup");
    Key(K::Back);
    Check(sh.ViewMode() == V::HomeGrid, "WLAN Back");
    DesktopShellLiveContext live{};
    sh.BindLiveContext(&live);
    Home();
    Tap(24, 50);
    Tap(252, 205);
    Check(sh.ViewMode() == V::HomeGrid, "Hidden clock and unread pill");
    sh.BindLiveContext(nullptr);
    Home();
    Tap(40, 228);
    Tap(280, 110);
    Tap(115, 110);
    Check(sh.CurrentApp() == A::Calculator && sh.ActiveSubTab() == 2, "Office Converter");
    Home();
    Key(K::Char, ' ');
    Tap(150, 61 + 23 + 8);
    Check(sh.MenuStyle() == e72_ui::E72MenuStyle::List, "Menu style");
    Key(K::Tab);
    Key(K::Back);
    Tap(160, 228);
    Tap(60, 70);
    Check(sh.ViewMode() == V::TaskSwitcher, "Task title is inert");
    Tap(275, 228);
    Check(sh.ViewMode() == V::HomeGrid, "Task cancel");
}
void Popup(A app, int count) noexcept
{
    Open(app);
    Tap(25, 230);
    const auto* n = Node(UiNodeKind::PopupMenu);
    Check(n && n->i0 == count && n->h == 136, "Popup six visible rows");
    if (!n)
        return;
    const int x = n->x + 12, y = n->y + 10;
    Tap(n->x + n->w - 10, y);
    Check(Node(UiNodeKind::PopupMenu) != nullptr, "Scrollbar never executes");
    Key(K::Up);
    n = Node(UiNodeKind::PopupMenu);
    Check(n && n->i1 == count - 1, "Popup cursor wraps");
    if (!n)
        return;
    for (int i = 0; i < 6; ++i)
    {
        const auto hit = UiGestureRouter::HitTestTree(DesktopShell::LastUiTree(), x, y + 21 * i);
        Check(hit.m_subIndex == count - 6 + i, "Scrolled popup row");
    }
    Tap(284, 230);
    Check(!Node(UiNodeKind::PopupMenu), "Popup Cancel");
}
void Catalog() noexcept
{
    DesktopShellLiveContext live{};
    int calls = 0;
    live.hostCtx = &calls;
    live.launchGbxPackage = [](void* ctx, std::string_view id) noexcept
    {
        ++*static_cast<int*>(ctx);
        return id == "gbx.clock";
    };
    Home();
    sh.BindLiveContext(&live);
    sh.OpenCatalogApp("gbx.clock", ++now);
    Check(calls == 1 && sh.ViewMode() == V::HomeGrid, "Successful package launch stops fallback");
    sh.OpenCatalogApp("gbx.emulators", ++now);
    Check(calls == 2 && sh.CurrentApp() == A::Emulators && sh.ActiveSubTab() == 1,
          "Live catalog preserves the browser tab");
    sh.OpenCatalogApp("gbx.ssh", ++now);
    Frame();
    const auto* strip = Node(UiNodeKind::TabStrip);
    Check(calls == 3 && sh.CurrentApp() == A::Terminal && strip && strip->userData &&
              static_cast<const TabStripData*>(strip->userData)->active == 1,
          "Live SSH shortcut opens the SSH tab");
    sh.BindLiveContext(nullptr);
    sh.OpenCatalogApp("gbx.books", ++now);
    Check(sh.CurrentApp() == A::BookReader, "Books alias");
    sh.OpenCatalogApp("gbx.telegram", ++now);
    Check(sh.CurrentApp() == A::TelegramCommunicator, "Telegram alias");
    Home();
}

void ProfileShortcuts() noexcept
{
    Open(A::Clock);
    sh.SetLocale(DesktopShell::Locale::Russian);
    Open(A::Profiles);
    const auto& tree = DesktopShell::LastUiTree();
    const auto* bar = Node(UiNodeKind::SoftKeyBar);
    Check(bar && tree.TextOf(bar->text0) == "Выбрать", "Profiles Select is localized");
    Key(K::Tab);
    Key(K::Tab);
    bar = Node(UiNodeKind::SoftKeyBar);
    Check(bar && tree.TextOf(bar->text0) == "Загрузка", "System Boot is localized");
    Tap(24, 230);
    Check(sh.ActiveSubTab() == 3, "Boot softkey opens the boot tab");
    Tap(160, 230);
    sh.HandleTouchGesture({G::SwipeLeft, 90, 120, 200, 120, -110, 0}, ++now);
    Frame();
    const auto* tasks = Node(UiNodeKind::TaskCarousel);
    Check(tasks && tasks->i1 == 1, "Swipe advances to the second recent task");
    Tap(10, 120);
    Check(sh.ViewMode() == V::ActiveApp && sh.CurrentApp() == A::Profiles && sh.ActiveSubTab() == 3,
          "Tapping outside the switcher preserves the active tab");
    sh.SetLocale(DesktopShell::Locale::English);
    Home();
}

void VaultControls() noexcept
{
    Open(A::SecurityVault);
    const auto* entry = Node(UiNodeKind::ListRow, 1);
    Check(entry, "Vault second entry");
    if (entry)
        Tap(entry->x + 10, entry->y + entry->h / 2);
    Check(sh.ActiveSubTab() == 1 && sh.ActiveCursor() == 1, "Vault opens selected login");
    Tap(25, 228);
    Check(sh.ActiveSubTab() == 0 && sh.ActiveCursor() == 1, "Vault Select keeps entry");
    const auto* tabs = Node(UiNodeKind::TabStrip);
    Check(tabs, "Vault tabs");
    if (tabs)
        Tap(tabs->x + tabs->w * 5 / 6, tabs->y + tabs->h / 2);
    const auto* scroll = Node(UiNodeKind::Scrollbar);
    Check(sh.ActiveSubTab() == 2 && scroll && scroll->i0 == 3 && scroll->i1 == 5 && scroll->i2 == 0,
          "Vault policy shows the first three of five actions");
    sh.HandleTouchGesture({G::SwipeDown, 160, 165, 160, 90, 0, 75}, ++now);
    Frame();
    scroll = Node(UiNodeKind::Scrollbar);
    const auto* lock = Node(UiNodeKind::SettingRow, 2);
    Check(sh.ActiveCursor() == 4 && scroll && scroll->i2 == 2 && lock &&
              (lock->flags & kFlagSelected) &&
              DesktopShell::LastUiTree().TextOf(lock->text0) == "Lock vault",
          "Swipe wraps to the fifth policy action");
    if (lock)
        Tap(lock->x + 10, lock->y + lock->h / 2);
    Check(Node(UiNodeKind::TextInput) && !Node(UiNodeKind::TabStrip), "Vault locks from policy");
    const auto* actions = Node(UiNodeKind::InfoRow, 1);
    Check(actions, "Vault unlock form actions");
    if (actions)
        Tap(actions->x + 12, actions->y + actions->h / 2);
    Check(Node(UiNodeKind::TabStrip), "Vault demo unlock by touch");
    Key(K::Char, 'l');
    actions = Node(UiNodeKind::InfoRow, 1);
    if (actions)
        Tap(actions->x + actions->w - 12, actions->y + actions->h / 2);
    Check(sh.ViewMode() == V::HomeGrid, "Vault form Back exits");
}

void Console() noexcept
{
    Popup(A::Terminal, 7);
    const auto* bar = Node(UiNodeKind::SoftKeyBar);
    Check(bar && DesktopShell::LastUiTree().TextOf(bar->text0) == "Options",
          "Terminal menu matches softkey");
    Tap(270, 32);
    const auto* strip = Node(UiNodeKind::TabStrip);
    Check(strip && strip->userData &&
              static_cast<const TabStripData*>(strip->userData)->active == 2,
          "Terminal UART tab");
    Popup(A::Shell, 8);
    for (char c : std::string_view{"help"})
        Key(K::Char, c);
    Key(K::Enter);
    Key(K::Tab);
    Tap(22, 228);
    Key(K::Up);
    const auto* menu = Node(UiNodeKind::PopupMenu);
    if (menu)
        Tap(menu->x + 10, menu->y + 5 + 5 * 21 + 9);
    const auto* pane = Node(UiNodeKind::TerminalPane);
    Check(pane && pane->i0 && pane->userData &&
              static_cast<const std::string_view*>(pane->userData)[pane->i0 - 1] == "gbx$ help_",
          "Last shell option restores history");
    Tap(22, 228);
    menu = Node(UiNodeKind::PopupMenu);
    if (menu)
        Tap(menu->x + 10, menu->y + 5 + 3 * 21 + 9);
    pane = Node(UiNodeKind::TerminalPane);
    Check(pane && pane->i1 == 2, "Font size remains independently selectable");
}

#include "DesktopLiveActions.hpp"

void Input() noexcept
{
    Popup(A::MailClient, 8);
    Popup(A::TelegramCommunicator, 7);
    Open(A::MailClient);
    Tap(64, 33);
    Tap(98, 97);
    Check(Node(UiNodeKind::MailFilterBar, 1) == nullptr, "Folder selected");
    Tap(306, 34);
    Tap(90, 140);
    auto* field = Node(UiNodeKind::TextInput, 2);
    Check(field && (field->flags & kFlagSelected), "Subject focus");
    Tap(270, 230);
    Check(Node(UiNodeKind::MailFilterBar), "Cancel compose");
    Open(A::TelegramCommunicator);
    Tap(126, 67);
    Key(K::Char, 'x');
    const auto* draft = Node(UiNodeKind::TextInput);
    Check(draft && DesktopShell::LastUiTree().TextOf(draft->text0) == "x",
          "Typed draft before send");
    Tap(301, 201);
    const auto* input = Node(UiNodeKind::TextInput);
    Check(input && DesktopShell::LastUiTree().TextOf(input->text0).empty(), "Send plane");
    Tap(10, 34);
    Check(Node(UiNodeKind::TabStrip), "Chat header Back");
    Open(A::MeshCommunicator);
    Tap(155, 35);
    Check(sh.ActiveSubTab() == 0, "Mesh channel stays in Chats");
    Tap(280, 35);
    Check(sh.ActiveSubTab() == 1, "Mesh Direct opens nodes");
    Tap(110, 45);
    Check(sh.ActiveSubTab() == 0, "Node opens a conversation");
    Open(A::FileManager);
    Tap(90, 70);
    Tap(60, 55);
    Check(sh.ActiveCursor() == 0 && Node(UiNodeKind::InfoRow), "File row selects actual entry");
    Open(A::Clock);
    Tap(20, 230);
    Tap(280, 34);
    Tap(55, 120);
    Tap(150, 120);
    Check(Node(UiNodeKind::InfoRow), "Stopwatch Lap");
    Tap(260, 120);
    Check(!Node(UiNodeKind::InfoRow), "Stopwatch Reset");
    Open(A::Calculator);
    Tap(30, 228);
    Check(sh.ActiveSubTab() == 1, "Tape softkey");
    Tap(260, 34);
    Tap(70, 38);
    Check(Node(UiNodeKind::PopupMenu), "Converter type");
    Tap(275, 230);
    Check(!Node(UiNodeKind::PopupMenu), "Converter cancel");
    Open(A::MailClient);
    Tap(25, 229);
    Key(K::Up);
    const auto* pop = Node(UiNodeKind::PopupMenu);
    if (pop)
        Tap(pop->x + 18, pop->y + 5 + 21 * 5 + 8);
    Check(!Node(UiNodeKind::PopupMenu) && Node(UiNodeKind::TextInput),
          "Scrolled eighth item opens message");
    Open(A::TelegramCommunicator);
    Tap(22, 227);
    Tap(22, 227);
    Check(Node(UiNodeKind::ChatHeader), "App popup Select");
    Home();
    sh.SetThemeEffectsEnabled(true);
    Key(K::Tab);
    const auto* moving = Node(UiNodeKind::StandbyShortcut, 1);
    Check(moving && moving->x >= 0 && moving->x < 320, "Outgoing slide visible");
    if (moving)
        Tap(moving->x + 10, moving->y + 10);
    Check(sh.CurrentApp() == A::Clock, "Outgoing slide resolves Business shortcut");
    sh.SetThemeEffectsEnabled(false);
    Home();
    sh.OpenPowerMenu(++now);
    Frame();
    Key(K::Down);
    Tap(24, 230);
    Check(sh.IsLocked(), "Power Select executes Lock");
}
} // namespace
int main()
{
    sh.SetThemeEffectsEnabled(false);
    Destinations();
    Catalog();
    ProfileShortcuts();
    VaultControls();
    Console();
    LiveMessages();
    LiveTabs();
    RssReader();
    Input();
    return failures ? 1 : 0;
}
