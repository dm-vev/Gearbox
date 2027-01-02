/*
 * Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
 * Layer: Tests — Host ASan/UBSan Verification | Module: GbxTests
 * File: TestLiveGames.cpp
 */
#include "LiveGameStorage.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellLiveContext.hpp"
#include "gbx/Applications/Emulators/Chip8Vm.hpp"
#include "gbx/Applications/Emulators/GameBoyVm.hpp"
#include "gbx/Applications/Emulators/NesVm.hpp"
#include "gbx/Applications/Emulators/ZMachineVm.hpp"
#include <cstdio>
#include <cstdlib>

namespace
{
using namespace live_games;
using namespace gbx::apps::desktop_shell;
using App = ActiveAppId;
using Key = ShellKey;
Storage storage;
std::array<std::uint16_t, DesktopShell::kFramebufferPixels> frame{};

void Check(bool condition, int line) noexcept
{
    if (!condition)
    {
        std::fprintf(stderr, "TestLiveGames failed at line %d\n", line);
        std::abort();
    }
}
#define EXPECT(expr) Check((expr), __LINE__)

struct Run
{
    EmulatorLiveLibrary lib{storage, &storage};
    DesktopShellLiveContext context{};
    DesktopShell sh{};
    std::uint64_t now = 100U;
    Run() noexcept
    {
        context.emulators = &lib;
        context.arcadePort = &storage;
        context.dungeonPort = &storage;
        sh.BindLiveContext(&context);
    }
    void Open(App app) noexcept { sh.OpenApp(app, now); }
    void Press(Key key, char ch = 0) noexcept { sh.HandleInput({key, ch, true}, ++now); }
    void Tap(std::int16_t x, std::int16_t y) noexcept
    {
        sh.HandleTouchGesture({gbx::api::input::TouchGestureKind::Tap, x, y, x, y, 0, 0}, ++now);
        sh.Render(frame);
    }
    void Command(char ch) noexcept { Press(Key::Char, ch); }
    void Step(std::uint32_t ms = 20) noexcept
    {
        now += ms;
        sh.Tick(now);
    }
    void Launch(std::size_t rom) noexcept
    {
        Open(App::Emulators);
        EXPECT(sh.ActiveSubTab() == 1 && !sh.NeedsContinuousTick());
        EXPECT(lib.RomCount() == 8);
        for (std::size_t i = 0; i < rom + 2; ++i)
        {
            Press(Key::Down);
        }
        sh.Render(frame);
        Press(Key::Enter);
        EXPECT(sh.ActiveSubTab() == 0 && lib.Session().active && sh.NeedsContinuousTick());
        sh.Render(frame);
    }
    void Audio() noexcept
    {
        const auto before = storage.samples;
        Step();
        EXPECT(storage.samples > before && storage.enabled);
        const auto audible = storage.samples;
        Command('M');
        Step();
        EXPECT(!storage.enabled && audible == storage.samples);
        Command('m');
        Step();
        EXPECT(storage.enabled && audible < storage.samples);
    }
};

void TestBrowser() noexcept
{
    Run r;
    storage.empty = true;
    r.Open(App::Emulators);
    EXPECT(storage.scans == 6 && r.lib.RomCount() == 0 && r.sh.ActiveSubTab() == 1);
    r.sh.Render(frame);
    r.Press(Key::Tab);
    EXPECT(!r.sh.ActiveStateAs<Chip8Vm>());
    storage.empty = false;
    storage.paged = true;
    r.Press(Key::Tab);
    EXPECT(r.lib.RomCount() == 24 && r.lib.HasNextPage());
    r.Press(Key::Tab);
    EXPECT(r.lib.RomCount() == 8 && !r.lib.HasNextPage());
    storage.paged = false;
    EXPECT(r.lib.RomAt(0)->path.view() == "/sd/roms/gb/Cave.Gb");
    EXPECT(r.lib.RomAt(2)->system == EmulatorSystemKind::Nes);
    EXPECT(r.lib.RomAt(5)->system == EmulatorSystemKind::InteractiveFiction);
    EXPECT(r.lib.RomAt(7)->path.view() == "/sd/roms/Loose.ch8" &&
           r.lib.RomAt(7)->system == EmulatorSystemKind::Chip8);
    r.sh.SetActiveCursor(6);
    r.Press(Key::Enter);
    EXPECT(!r.lib.Session().active && r.sh.ActiveSubTab() == 1 && !r.sh.ActiveStateAs<Chip8Vm>());
    r.sh.SetActiveCursor(2);
    storage.noMemory = true;
    r.Press(Key::Enter);
    EXPECT(!r.lib.Session().active && !storage.busy);
    storage.noMemory = false;
    storage.shortRead = true;
    r.Press(Key::Enter);
    EXPECT(!r.lib.Session().active && !storage.busy);
    storage.shortRead = false;
    r.context.emulators = nullptr;
    r.Open(App::Emulators);
    r.sh.Render(frame);
    EXPECT(r.sh.ActiveSubTab() == 1 && !r.sh.ActiveStateAs<Chip8Vm>());
    r.Press(Key::Enter);
    EXPECT(r.sh.CurrentApp() == App::NativeGames);
}

void TestChip() noexcept
{
    Run r;
    r.Launch(7);
    EXPECT(r.sh.ActiveEmulatorCore() == 0);
    r.Audio();
    auto* vm = r.sh.ActiveStateAs<Chip8Vm>();
    const auto cycles = vm->CycleCount();
    r.Command('s');
    EXPECT(r.lib.Session().message == "State saved");
    r.Step();
    EXPECT(vm->CycleCount() > cycles);
    r.Press(Key::Back);
    EXPECT(!storage.enabled && !r.lib.Session().active);
    r.Launch(3);
    r.Command('l');
    vm = r.sh.ActiveStateAs<Chip8Vm>();
    EXPECT(vm->CycleCount() == cycles);
    r.Step();
    const auto later = vm->CycleCount();
    StaticString<64> path{};
    EXPECT(EmulatorLiveLibrary::FormatSavePath(r.lib.Session().crc, ".state", path));
    auto* f = storage.Find(path.view());
    EXPECT(f && f->length > 4000);
    f->data[41] ^= 1;
    r.Command('l');
    EXPECT(r.lib.Session().message == "Load failed" && vm->CycleCount() == later);
    f->length = 4;
    r.Command('l');
    EXPECT(vm->CycleCount() == later);
}

void TestGameBoy() noexcept
{
    {
        Run r;
        r.Launch(0);
        EXPECT(r.sh.ActiveEmulatorCore() == 1);
        auto* vm = r.sh.ActiveStateAs<GameBoyVm>();
        vm->WriteByte(0x2000, 4);
        EXPECT(vm->ReadByte(0x4000) == 0x42);
        vm->WriteByte(0, 10);
        vm->WriteByte(0xA000, 77);
        vm->WriteByte(0xFF26, 128);
        vm->WriteByte(0xFF12, 240);
        vm->WriteByte(0xFF14, 128);
        r.Audio();
        vm->WriteByte(0xC100, 43);
        r.Command('s');
        EXPECT(r.lib.Session().message == "State saved");
        vm->WriteByte(0xA000, 99);
        storage.failWrite = true;
        r.Press(Key::Back);
        EXPECT(r.lib.Session().active);
        storage.failWrite = false;
        r.Press(Key::Back);
        EXPECT(!storage.busy && !storage.enabled);
    }
    Run r;
    r.Launch(0);
    auto* vm = r.sh.ActiveStateAs<GameBoyVm>();
    vm->WriteByte(0, 10);
    EXPECT(vm->ReadByte(0xA000) == 99);
    r.Command('l');
    EXPECT(vm->ReadByte(0xA000) == 77 && vm->ReadByte(0xC100) == 43);
    EXPECT(vm->ActiveRomBank() == 4);
    r.Audio();
    r.Launch(1);
    r.Command('l');
    EXPECT(r.lib.Session().message == "Load failed");
}

void TestNes() noexcept
{
    Run r;
    r.Launch(2);
    EXPECT(r.sh.ActiveEmulatorCore() == 2);
    auto* vm = r.sh.ActiveStateAs<NesVm>();
    vm->WriteByte(0x8000, 2);
    vm->WriteByte(0x6000, 39);
    EXPECT(vm->PeekByte(0x8000) == 0x98);
    vm->WriteByte(0x4015, 1);
    vm->WriteByte(0x4000, 15);
    vm->WriteByte(0x4002, 50);
    r.Audio();
    r.Command('s');
    EXPECT(r.lib.Session().message == "State saved");
    vm->WriteByte(0x6000, 57);
    r.sh.ReturnHome();
    EXPECT(!storage.enabled && !storage.busy);
    r.Launch(2);
    vm = r.sh.ActiveStateAs<NesVm>();
    EXPECT(vm->PeekByte(0x6000) == 57);
    r.Command('l');
    EXPECT(vm->PeekByte(0x6000) == 39 && vm->PeekByte(0x8000) == 0x98);
    r.Audio();
}

void TestStories() noexcept
{
    Run r;
    for (auto i : {5U, 6U})
    {
        r.Launch(i);
        EXPECT(r.sh.ActiveEmulatorCore() == 3 && !storage.enabled);
        r.Step();
        auto* vm = r.sh.ActiveStateAs<ZMachineVm>();
        EXPECT(vm->HasQuit() && vm->Version() == (i == 5 ? 3 : 5));
        r.Command('s');
        EXPECT(r.lib.Session().message == "State saved");
        r.Launch(i);
        vm = r.sh.ActiveStateAs<ZMachineVm>();
        EXPECT(!vm->HasQuit());
        r.Command('l');
        EXPECT(vm->HasQuit() && vm->StepCount() > 0);
    }
}

void TestBrowserTouch() noexcept
{
    Run r;
    r.Open(App::Emulators);
    r.sh.SetActiveCursor(9);
    r.sh.Render(frame);
    // Rows 4..9 are visible. The first row is ROM 2, not the built-in Arcade entry.
    r.Tap(80, 60);
    EXPECT(r.sh.CurrentApp() == App::Emulators && r.lib.Session().active &&
           r.sh.ActiveEmulatorCore() == 2 && r.sh.ActiveStateAs<NesVm>());
    r.Tap(26, 227);
    EXPECT(!r.lib.Session().active && r.sh.ActiveSubTab() == 1);
}

void TestGames() noexcept
{
    using namespace native_games;
    using namespace roguelike;
    EXPECT(ArcadeSavePersistence::SaveScores({90, 0}, storage).is_ok());
    {
        Run r;
        r.Open(App::NativeGames);
        EXPECT(r.sh.NeedsContinuousTick());
        auto* g = r.sh.ActiveStateAs<ArcadeGameEngine>();
        EXPECT(g->HighScore() == 90);
        r.Press(Key::Tab);
        EXPECT(g->HighScore() == 0);
        for (int i = 0; i < 10; ++i)
        {
            r.Step(120);
        }
        EXPECT(g->Ticks() == 10 && g->Score() == 15);
        r.sh.Render(frame);
        r.Tap(24, 228);
        EXPECT(g->State() == PlayState::Paused);
        r.Tap(24, 228);
        EXPECT(g->State() == PlayState::Running);
        r.Command('p');
        r.Step(500);
        EXPECT(g->Ticks() == 10);
        r.Press(Key::Back);
        EXPECT(!r.sh.NeedsContinuousTick());
    }
    Run r;
    r.Open(App::NativeGames);
    auto* g = r.sh.ActiveStateAs<ArcadeGameEngine>();
    EXPECT(g->Ticks() == 10 && g->Mode() == ArcadeMode::Breakout && g->HighScore() == 15);
    const auto scores = ArcadeSavePersistence::LoadScores(storage);
    EXPECT(scores && scores->snakeBest == 90 && scores->breakoutBest == 15);
    r.Open(App::Roguelike);
    EXPECT(r.sh.NeedsContinuousTick());
    auto* d = r.sh.ActiveStateAs<DungeonEngine>();
    r.sh.Render(frame);
    const auto first = frame;
    r.Step(400);
    r.sh.Render(frame);
    EXPECT(first != frame && d->Turns() == 0);
    for (auto key : {Key::Left, Key::Right, Key::Up, Key::Down})
    {
        r.Press(key);
        if (d->Turns())
        {
            break;
        }
    }
    const auto x = d->PlayerX(), y = d->PlayerY();
    EXPECT(d->Turns() == 1);
    r.sh.ReturnHome();
    r.Open(App::Roguelike);
    d = r.sh.ActiveStateAs<DungeonEngine>();
    EXPECT(d->Turns() == 1 && x == d->PlayerX() && y == d->PlayerY());
    const auto best = DungeonSavePersistence::LoadBestRun(storage);
    EXPECT(best && best->maxDepth == 1);
    r.sh.Render(frame);
    r.Tap(24, 228);
    EXPECT(d->Turns() == 0);
}
} // namespace

int main()
{
    TestBrowser();
    TestChip();
    TestGameBoy();
    TestNes();
    TestStories();
    TestBrowserTouch();
    TestGames();
    std::puts("TestLiveGames: PASS");
}
