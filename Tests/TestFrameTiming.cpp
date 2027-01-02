/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 * Layer: Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File: TestFrameTiming.cpp
 */
#include "Stage1StorageHarness.hpp"
#include "TDeckFrameSchedule.hpp"
#include "gbx/Api/Input/TouchEvent.hpp"
#include "gbx/Api/UserInterface/UiRenderPipeline.hpp"
#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>

namespace
{
using namespace gbx::apps::desktop_shell;
using namespace gbx::api::user_interface::tree;
using Clock = std::chrono::steady_clock;
using Frame = std::array<std::uint16_t, DesktopShell::kFramebufferPixels>;
Frame g_pixels{}, g_wallpaper{};
DesktopShell g_shell{};
DesktopShellLiveContext g_live{};

void Check(bool ok, const char* reason)
{
    if (!ok)
    {
        std::fprintf(stderr, "FAIL %s\n", reason);
        std::abort();
    }
}

template <typename Shell> std::size_t TransferPixels(const Shell& shell)
{
    const auto area = [](auto r) { return std::size_t((r.width + (r.x & 1) + 1) & ~1) * r.height; };
    if constexpr (requires { shell.LastRenderedRegions(); })
    {
        std::size_t total{};
        for (const auto r : shell.LastRenderedRegions())
        {
            total += area(r);
        }
        return total;
    }
    return area(shell.LastRenderedDirtyRect());
}

template <typename Update> void Benchmark(const char* label, Update update)
{
    std::array<long long, 96> samples{};
    long long sum{};
    std::size_t pixels{};
    for (unsigned i = 0; i < samples.size(); ++i)
    {
        const auto start = Clock::now();
        update(i);
        g_shell.Render(g_pixels);
        samples[i] =
            std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
        sum += samples[i];
        pixels += TransferPixels(g_shell);
    }
    std::sort(samples.begin(), samples.end());
    std::printf("%s mean_ns=%lld p95_ns=%lld mean_pixels=%zu\n", label, sum / 96, samples[91],
                pixels / 96);
}

void BenchmarkTree(unsigned width)
{
    UiTree tree{};
    const auto start = Clock::now();
    for (unsigned i = 0; i < 1000; ++i)
    {
        tree.Reset();
        UiBuilder builder{tree, E72ThemeId::ZodiumGraphite};
        const auto root = builder.BeginScreen();
        for (unsigned j = 0; j < width; ++j)
        {
            builder.AddNode(root, UiNodeKind::Label, 10, UiSizeMode::Fixed);
        }
        Check(tree.NodeCount() == width + 1, "child count");
    }
    const auto ns =
        std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
    std::printf("tree width=%u ns_per_child=%lld\n", width,
                static_cast<long long>(ns) / (1000 * width));
    NodeId id = tree.Node(tree.Root()).firstChild;
    for (NodeId i = 1; i <= width; ++i)
    {
        Check(id == i && tree.Node(id).parent == tree.Root(), "sibling order");
        id = tree.Node(id).nextSibling;
    }
    Check(id == kInvalidNode, "sibling terminator");
    Check(tree.Node(tree.Root()).lastChild == width, "cached tail");
    tree.Reset();
    UiBuilder b{tree, E72ThemeId::ZodiumGraphite};
    const auto root = b.BeginScreen();
    Check(tree.Node(root).lastChild == kInvalidNode, "reused parent has no stale tail");
    const auto parent = b.AddNode(root, UiNodeKind::VStack);
    const auto nested = b.AddNode(parent, UiNodeKind::Label);
    const auto last = b.AddNode(root, UiNodeKind::Label);
    Check(tree.Node(root).lastChild == last && tree.Node(parent).lastChild == nested &&
              tree.Node(parent).nextSibling == last,
          "interleaved parents maintain independent tails");
}

void RunFrames()
{
    WallpaperCache::Instance().AttachExternalBuffer(g_wallpaper);
    g_shell.BindLiveContext(&g_live);
    LiveWallClockSnapshot clock{};
    clock.synced = true;
    g_shell.SetLiveWallClock(clock);
    g_shell.Tick(1000);
    g_shell.Render(g_pixels);
    Benchmark("full_home", [](unsigned) { g_shell.MarkDirty(); });
    Benchmark("battery", [](unsigned i) { g_shell.SetBatteryState(45U + i % 2U, i % 2U != 0U); });
    Benchmark("input_home",
              [](unsigned i)
              {
                  const auto now = 2000ULL + i * 150ULL;
                  g_shell.HandleInput({i % 2U ? ShellKey::Left : ShellKey::Right, 0, true}, now);
                  g_shell.Tick(now + 48);
              });
    g_shell.Tick(18000);
    g_shell.OpenApp(ActiveAppId::Calculator, 18000);
    g_shell.Render(g_pixels);
    Benchmark("clock_strips",
              [&](unsigned i)
              {
                  clock.minute = static_cast<std::uint8_t>(1 + i % 58U);
                  g_shell.SetLiveWallClock(clock);
              });
    Check(TransferPixels(g_shell) == 16000 && g_shell.LastRenderedRegions().size() == 2,
          "separate clock strips");
    WallpaperCache::Instance().DetachExternalBuffer();
}
using namespace gbx::system_image::detail;
using gbx::api::graphics::Rectangle;
using gbx::hardware::realizations::Esp32S3Spi2BusArbiter;
struct Panel
{
    unsigned calls{};
    bool fail{};
    panel::DirtyRect last{};
    bool BlitDamageBand(const std::uint16_t*, panel::DirtyRect band) noexcept
    {
        ++calls;
        last = band;
        return !fail;
    }
};

void CheckLeases()
{
    std::array<std::uint8_t, 512> disk{};
    gbx::stage1_test::VirtualSdhcSpiPort port{disk};
    Esp32S3Spi2BusArbiter bus(port);
    Check(bus.InitializeBus().is_ok(), "bus initialization");
    const auto slots = bus.RegisterDefaultDevices().value();
    const std::array<Rectangle, 2> dirty{{{-5, 0, 325, 50}, {0, 230, 320, 20}}};
    DisplayPump work(dirty);
    Panel driver{};
    const auto send = [&]()
    { return work.Present(bus, slots.displaySlot, driver, g_pixels.data(), 1); };
    const auto sd = bus.AcquireBus(slots.storageSlot, 0U);
    Check(sd && !send() && !driver.calls && work.Pending(), "no write after denied lease");
    Check(bus.ReleaseBus(sd->ticketId).is_ok(), "SD release");
    Check(!send() && driver.last.y0 == 0 && driver.last.y1 == 23, "first DMA pair");
    const auto radio = bus.AcquireBus(slots.radioSlot, 0U);
    Check(radio && !send() && driver.calls == 1, "radio can run between bands");
    Check(bus.ReleaseBus(radio->ticketId).is_ok(), "radio release");
    driver.fail = true;
    Check(!send() && driver.last.y0 == 24, "faulting DMA band");
    driver.fail = false;
    Check(!send() && driver.last.y0 == 24 && driver.last.y1 == 47, "resume unsent band");
    Check(!send() && driver.last.y0 == 48 && driver.last.y1 == 49, "short band");
    Check(send() && driver.last.y0 == 230 && driver.last.y1 == 239 && !work.Pending(),
          "disjoint tail");
    Check(!port.m_csOverlapDetected && driver.calls == 5, "exclusive SPI2 ownership");
}

void CompareFrame(const char* reason)
{
    static Frame expected{};
    g_shell.Render(g_pixels);
    const auto actual = TransferPixels(g_shell);
    g_shell.MarkDirty();
    g_shell.Render(expected);
    for (unsigned i = 0; i < expected.size(); ++i)
    {
        if (g_pixels[i] != expected[i])
        {
            std::fprintf(stderr, "%s mismatch at %u,%u actual=%x expected=%x\n", reason, i % 320,
                         i / 320, g_pixels[i], expected[i]);
            Check(false, reason);
        }
    }
    Check(actual < g_pixels.size(), reason);
}

void CheckDamage()
{
    g_shell.ReturnHome();
    g_shell.Tick(19000);
    g_shell.Render(g_pixels);
    g_shell.SetBatteryState(7, true);
    CompareFrame("battery");
    std::uint64_t now = 20000;
    for (const auto key :
         {ShellKey::Right, ShellKey::Down, ShellKey::Down, ShellKey::Up, ShellKey::Up,
          ShellKey::Menu, ShellKey::Left, ShellKey::Up, ShellKey::Down, ShellKey::Right})
    {
        g_shell.HandleInput({key, 0, true}, now);
        if (key == ShellKey::Menu)
        {
            g_shell.Tick(now + 210);
            g_shell.Render(g_pixels);
        }
        else
        {
            for (unsigned t : {16U, 48U, 120U})
            {
                g_shell.Tick(now + t);
                CompareFrame("focus");
            }
        }
        now += 250;
    }
    g_shell.OpenApp(ActiveAppId::Calculator, now);
    g_shell.Render(g_pixels);
    auto clock = g_shell.LiveClock();
    ++clock.minute;
    g_shell.SetLiveWallClock(clock);
    CompareFrame("clock");
    g_shell.SetBatteryState(20, false);
    g_shell.ToggleTheme();
    g_shell.Render(g_pixels);
    Check(TransferPixels(g_shell) == 76800, "theme overrides partial damage");
    UiDirtyTracker tracker;
    for (int i = 0; i < 12; ++i)
    {
        tracker.MarkDirty({static_cast<std::int16_t>(i * 20), 0, 8, 8});
    }
    Check(tracker.RectCount() == 8 && tracker.BoundingRect().width == 228, "bounded overflow");
}

void CheckSchedule()
{
    FrameSchedule schedule;
    Check(schedule.ServicesDue(10) && !schedule.ServicesDue(14) && schedule.LinkDue(14) &&
              schedule.ServicesDue(18),
          "cooperative fairness under load");
    Check(schedule.MaintenanceDue(1) && !schedule.MaintenanceDue(999) &&
              schedule.MaintenanceDue(1001),
          "maintenance cadence");
    g_shell.ReturnHome();
    g_shell.Tick(30000);
    g_shell.Render(g_pixels);
    std::array<std::uint8_t, 512> disk{};
    gbx::stage1_test::VirtualSdhcSpiPort port{disk};
    Esp32S3Spi2BusArbiter bus(port);
    Check(bus.InitializeBus().is_ok(), "frame bus");
    const auto slots = bus.RegisterDefaultDevices().value();
    Panel driver{};
    const auto present = [&](unsigned ms, bool input)
    { return schedule.Present(g_shell, ms, input, bus, slots.displaySlot, driver, g_pixels); };
    Check(!present(30001, false) && !driver.calls, "idle emits no transfer");
    const auto start = Clock::now();
    g_shell.HandleInput({ShellKey::Right, 0, true}, 30002);
    Check(present(30002, true) && driver.calls, "input bypasses pacing");
    const auto latency =
        std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
    std::printf("input_to_mock_present_us=%lld\n", static_cast<long long>(latency));
    Check(!present(30010, false) && present(30018, false), "animation paced at 16 ms");
}

void CheckTouchSchedule()
{
    using gbx::api::input::TouchEvent;
    using gbx::api::input::TouchPhase;
    FrameSchedule schedule;
    g_shell.BindLiveContext(nullptr);
    g_shell.OpenApp(ActiveAppId::TelegramCommunicator, 31000);
    g_shell.Tick(31000);
    g_shell.Render(g_pixels);
    const auto feed = [](TouchPhase phase, std::int16_t y, std::uint64_t ms)
    {
        (void)g_shell.HandleTouch(TouchEvent::single(
            0, phase, {160, y}, gbx::foundation::MonotonicTime{ms * 1'000'000ULL}));
    };
    Check(!g_shell.NeedsContinuousTick(), "idle list");
    feed(TouchPhase::Began, 160, 31000);
    Check(g_shell.NeedsContinuousTick(), "contact keeps the frame scheduler active");
    feed(TouchPhase::Moved, 136, 31016);
    feed(TouchPhase::Ended, 136, 31020);
    Check(g_shell.ActiveCursor() == 1 && g_shell.NeedsContinuousTick(),
          "release starts momentum without repeating the drag");
    Check(schedule.TickDue(31020, true, g_shell) && !schedule.TickDue(31035, false, g_shell) &&
              schedule.TickDue(31036, false, g_shell),
          "momentum advances on a 16 ms frame without fresh input");
    g_shell.Tick(31036);
    Check(g_shell.ActiveCursor() == 2, "scheduled tick advances one row");
    g_shell.HandleInput({ShellKey::Up, 0, true}, 31037);
    Check(g_shell.ActiveCursor() == 1 && !g_shell.NeedsContinuousTick(),
          "physical input cancels momentum and restores idle pacing");
}
} // namespace
int main()
{
    BenchmarkTree(16);
    BenchmarkTree(95);
    RunFrames();
    CheckLeases();
    CheckDamage();
    CheckSchedule();
    CheckTouchSchedule();
    return 0;
}
