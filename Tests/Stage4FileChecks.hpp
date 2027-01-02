// Gearbox6 OS — File operations must follow the highlighted row after a refresh.
#pragma once
#include "Stage4ShellChecks.hpp"

namespace
{
void TestFileSelection() noexcept
{
    using K = ds::ShellKey;
    MemFs mem{};
    CHECK(mem.Put("/sd/sub", {}, true) && mem.Put("/sd/sub/-first", {}) && mem.Put("/sd/a", {}) &&
          mem.Put("/sd/b", {}) && mem.Put("/sd/c", {}));
    FakeFmPort port{mem};
    gbx::apps::file_manager::FileBrowserLiveVfs files{port};
    ShellFixture f{};
    f.live.files = &files;
    f.shell.OpenApp(App::FileManager, 100);
    std::uint64_t now = 100;
    auto key = [&](K k, char c = 0) { f.shell.HandleInput({k, c, true}, ++now); };
    auto action = [&](int index)
    {
        key(K::Menu);
        for (int i = 0; i < index; ++i)
            key(K::Down);
        key(K::Enter);
    };
    auto selected = [&](std::string_view name)
    {
        f.Draw(++now);
        const auto* row = f.Find(Kind::ListRow, f.shell.ActiveCursor());
        return row && (row->flags & ui::kFlagSelected) &&
               f.shell.LastUiTree().TextOf(row->text0) == name &&
               files.CursorIndex() == f.shell.ActiveCursor() && files.SelectedEntry() &&
               files.SelectedEntry()->name.view() == name;
    };
    key(K::Down);
    key(K::Down);
    CHECK(selected("b"));
    action(5); // Delete a middle entry, then rename its successor without moving.
    CHECK(!mem.Find("/sd/b") && selected("c"));
    action(4);
    key(K::Backspace);
    key(K::Char, '0');
    key(K::Enter);
    CHECK(mem.Find("/sd/0") && !mem.Find("/sd/c") && selected("0"));
    action(1);
    action(2); // Same directory, must leave the staged copy available for retry.
    CHECK(selected("0"));
    key(K::Up);
    key(K::Enter);
    CHECK(files.CurrentPath() == "/sd/sub");
    action(2);
    CHECK(mem.Find("/sd/sub/0") && selected("0"));
    action(5);
    CHECK(!mem.Find("/sd/sub/0") && selected("-first"));
    key(K::Back);
    key(K::Down);
    key(K::Down);
    CHECK(selected("a"));
    action(5);
    CHECK(selected("0"));
    port.failListing = true;
    action(5);
    CHECK(!mem.Find("/sd/0") && !files.SelectedEntry());
    action(5);
    CHECK(mem.Find("/sd/sub"));
}
} // namespace
