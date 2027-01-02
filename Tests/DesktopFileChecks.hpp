// Gearbox6 OS — Live Files must report unavailable storage and unsuccessful operations.
#pragma once
#include "Stage4LiveTestHarness.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include <cstdio>

namespace
{
bool TestFileErrors() noexcept
{
    using namespace gbx::apps::desktop_shell;
    using namespace gbx::test::stage4;
    MemFs mem{};
    FakeFmPort port{mem};
    gbx::apps::file_manager::FileBrowserLiveVfs files{port};
    DesktopShellLiveContext live{};
    DesktopShell shell{};
    shell.SetThemeEffectsEnabled(false);
    std::array<std::uint16_t, DesktopShell::kFramebufferPixels> frame{};
    std::uint64_t now = 100;
    auto key = [&](ShellKey k) { shell.HandleInput({k, 0, true}, ++now); };
    auto has = [&](std::string_view label)
    {
        shell.Render(frame);
        const auto& tree = shell.LastUiTree();
        for (std::uint16_t i = 0; i < tree.NodeCount(); ++i)
            if (tree.TextOf(tree.Node(i).text0) == label)
                return true;
        return false;
    };
    shell.OpenApp(ActiveAppId::FileManager, now);
    key(ShellKey::Enter);
    bool ok = has("relay_log.txt");
    shell.BindLiveContext(&live);
    key(ShellKey::Enter);
    ok &= has("Files unavailable") && has("microSD Card") && !has("relay_log.txt");
    shell.ReturnHome();
    live.files = &files;
    port.failListing = true;
    shell.OpenApp(ActiveAppId::FileManager, ++now);
    ok &= has("Cannot read directory");
    key(ShellKey::Enter);
    ok &= has("Cannot read directory") && !has("relay_log.txt");
    port.failListing = false;
    ok &= mem.Put("/sd/item", {}).is_ok();
    shell.ReturnHome();
    shell.OpenApp(ActiveAppId::FileManager, ++now);
    key(ShellKey::Menu);
    key(ShellKey::Down);
    key(ShellKey::Down);
    key(ShellKey::Enter);
    ok &= has("Paste failed") && has("item");
    key(ShellKey::Menu);
    key(ShellKey::Up);
    key(ShellKey::Up);
    ok &= port.Remove("/sd/item").is_ok();
    key(ShellKey::Enter);
    ok &= has("Delete failed");
    if (!ok)
        std::fprintf(stderr, "FAIL: Files live availability or operation feedback\n");
    return ok;
}
} // namespace
