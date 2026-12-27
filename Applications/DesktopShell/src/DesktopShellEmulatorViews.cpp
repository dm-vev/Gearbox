/* Gearbox6 OS — DesktopShellEmulatorViews.cpp — Games, Breakout, Dungeon & emulators. */
#include "DesktopShellAppSeeds.hpp"
#include "DesktopShellDemoRoms.hpp"
#include "DesktopShellEmulatorGfx.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/Emulators/Chip8Vm.hpp"
#include "gbx/Applications/Emulators/EmulatorLiveRuntime.hpp"
#include "gbx/Applications/Emulators/GameBoyVm.hpp"
#include "gbx/Applications/Emulators/NesVm.hpp"
#include "gbx/Applications/Emulators/ZMachineVm.hpp"
#include "gbx/Applications/NativeGames/ArcadeSavePersistence.hpp"
#include "gbx/Applications/Roguelike/DungeonSavePersistence.hpp"
#include "gbx/Foundation/Format.hpp"
#include <algorithm>
#include <array>

namespace gbx::apps::desktop_shell::views
{
namespace
{
using Cv = api::graphics::Rgb565Canvas;
using namespace api::graphics::e72;
using namespace api::user_interface::tree;
using namespace app_seeds;
using namespace demo_roms;
using namespace emu_gfx;
using namespace emulators;
using i32 = std::int32_t;
using u32 = std::uint32_t;
struct EmuUi
{
    std::array<u16, 6U> brk{0x7FFU, 0x7FFU, 0x77FU, 0x63BU, 0x729U, 0x401U};
    std::array<char, 325U> map{};
    int padX{107}, bx{184}, by{96}, vx{3}, vy{-3}, px{11}, py{8}, score{1450}, bkLv{2}, lives{3},
        hp{18}, fl{3}, gold{140}, dgLv{2};
    bool paused{false};
} g_ui{};
struct EmuBests
{
    native_games::ArcadeHighScores arc{};
    roguelike::DungeonBestRun dg{};
} g_best{};
void SyncGameBests(const DesktopShell& sh, bool isArcade) noexcept
{
    using AP = native_games::ArcadeSavePersistence;
    using DP = roguelike::DungeonSavePersistence;
    auto* c = sh.LiveContext();
    const u32 sc = u32(std::max(0, g_ui.score)), au = u32(std::max(0, g_ui.gold));
    const u16 fl = u16(std::max(0, g_ui.fl)), lv = u16(std::max(0, g_ui.dgLv));
    const bool ab = isArcade && sc > g_best.arc.breakoutBest;
    const bool db =
        !isArcade && (fl > g_best.dg.maxDepth || lv > g_best.dg.maxLevel || au > g_best.dg.maxGold);
    ab ? (g_best.arc.breakoutBest = sc,
          (c && c->arcadePort) ? (void)AP::SaveScores(g_best.arc, *c->arcadePort) : void())
       : void();
    db ? (g_best.dg = {std::max(g_best.dg.maxDepth, fl), std::max(g_best.dg.maxLevel, lv),
                       std::max(g_best.dg.maxGold, au)},
          (c && c->dungeonPort) ? (void)DP::SaveBestRun(g_best.dg, *c->dungeonPort) : void())
       : void();
}
void DrawBreakout(const void*, Cv& c, i32 x, i32 y, i32 w, i32 h) noexcept
{
    const int px = x + 10, py = y + 7, pw = w - 20, ph = h - 15;
    const int bx = px + g_ui.bx, by = py + g_ui.by, pX = px + g_ui.padX, pY = py + ph - 18;
    DrawBezel(c, px, py, pw, ph), Grd(c, px, py, pw, ph, 0, 0x0863U, 0x1107U);
    for (int i = 0; i < 71; ++i)
    {
        i < 15 ? Box(c, px + 10 + i * 20, py, 1, ph, 0x8DDFU, 20U) : void();
        i < 8 ? Box(c, px, py + 8 + i * 20, pw, 1, 0x8DDFU, 20U) : void();
        if (i < 66 && ((g_ui.brk[static_cast<std::size_t>(i / 11)] >> (i % 11)) & 1U))
        {
            const int x0 = px + 8 + (i % 11) * 26, y0 = py + 7 + (i / 11) * 12, r = i / 11;
            Box(c, x0, y0 + 1, 24, 10, 0x0021U),
                Grd(c, x0, y0, 24, 10, 1, kBrickTop[r], kBrickBot[r]);
            Box(c, x0 + 1, y0, 22, 1, 0xFFFFU, 192U), Box(c, x0 + 1, y0 + 1, 22, 3, 0xFFFFU, 42U);
        }
        const int k = 71 - i, rd = std::max(2, 6 - k), tx = bx - k * g_ui.vx - rd;
        i >= 66 ? Rnd(c, tx, by - k * g_ui.vy - rd, rd * 2, rd * 2, rd, 0x769FU, 72U) : void();
    }
    Rnd(c, bx - 11, by - 11, 22, 22, 11, 0x567FU, 58U);
    Grd(c, bx - 5, by - 5, 10, 10, 5, 0xFFFFU, 0x7EDFU);
    Rnd(c, pX, pY + 2, 66, 10, 5, 0x0022U), Grd(c, pX, pY, 66, 10, 5, 0xF7FFU, 0x02D7U);
    Grd(c, pX + 9, pY, 48, 10, 1, 0xFFFFU, 0x5B30U), Box(c, pX + 4, pY + 1, 58, 1, 0xFFFFU);
}
void DrawDungeon(const void*, Cv& c, i32 x, i32 y, i32 w, i32 h) noexcept
{
    const int px = x + 10, py = y + 7, oy = py + 4;
    DrawBezel(c, px, py, w - 20, h - 15), Box(c, px, py, w - 20, h - 15, 0x0862U);
    const char* m = g_ui.map.data();
    for (int idx = 0; idx < 329; ++idx)
    {
        if (idx >= 325)
        {
            const int fx = px + 6 + kTorchCoords[idx * 2 - 650] * 12;
            const int fy = oy + 6 + kTorchCoords[idx * 2 - 649] * 11;
            Rnd(c, fx - 18, fy - 18, 36, 36, 18, 0xFD88U, 36U);
            Rnd(c, fx - 9, fy - 9, 18, 18, 9, 0xFD88U, 62U), Box(c, fx - 1, fy, 3, 5, 0x5163U);
            Box(c, fx - 2, fy - 4, 5, 4, 0xFBC0U), Box(c, fx - 1, fy - 5, 3, 4, 0xFF92U);
            continue;
        }
        const int r = idx / 25, col = idx % 25, tx = px + col * 12, ty = oy + r * 11;
        const int r0 = std::max(0, r - 1) * 25, r1 = std::min(12, r + 1) * 25, rm = r * 25;
        const int c0 = col ? col - 1 : 0, c1 = col < 24 ? col + 1 : 24, s = (col * 13 + r * 7) % 17;
        const int n8 = m[r0 + c0] + m[r0 + col] + m[r0 + c1] + m[rm + c0] + m[rm + c1];
        const bool a = (n8 + m[r1 + c0] + m[r1 + col] + m[r1 + c1]) > 280;
        const char t = m[idx];
        const u16 k = t == '@' ? 0xFFFFU : (t == 'g' ? 0x9FDAU : (t == '$' ? 0xFE88U : 0x677FU));
        if (t == '#')
        {
            a ? (Grd(c, tx, ty, 11, 10, 1, 0x8411U, (s & 1) ? 0x52ADU : 0x424BU),
                 Box(c, tx + 1, ty, 9, 1, 0xB575U), Box(c, tx + 1, ty + 8, 9, 1, 0x2147U))
              : void();
            continue;
        }
        Box(c, tx, ty, 12, 11, (s % 3) ? 0x2126U : 0x2947U);
        t == '.' ? Box(c, tx + 5, ty + 5, 2, 2, 0x630EU) : Rnd(c, tx + 1, ty, 10, 11, 4, k, 38U);
        t != '.' ? Txt(c, tx + 6, ty - 1, 12, {&t, 1U}, k, 12, 1) : void();
    }
}
void DrawEmuRuntime(const void* ctx, Cv& c, i32 x, i32 y, i32 w, i32 h) noexcept
{
    const auto* sh = static_cast<const DesktopShell*>(ctx);
    const u8 core = sh ? (sh->ActiveEmulatorCore() % 4U) : 0U;
    const int sx = x + (w - 160) / 2, sy = y + 20;
    if (!sh || core == 3U)
    {
        const int bx = x + 16, bw = w - 32;
        DrawBezel(c, bx, y + 10, bw, h - 32), Box(c, bx, y + 10, bw, h - 32, 0x10A3U);
        std::array<char, 256U> buf{};
        const auto* zm = sh ? sh->ActiveStateAs<ZMachineVm>() : nullptr;
        std::string_view rem{buf.data(), zm ? zm->CopyTranscript(buf) : 0U};
        for (int r = 0; !rem.empty() && r < 8; ++r)
        {
            const std::size_t nl = rem.find('\n');
            Txt(c, x + 24, y + 16 + r * 17, 16, rem.substr(0U, nl), 0xD772U, w - 48, 2);
            rem = nl == std::string_view::npos ? std::string_view{} : rem.substr(nl + 1U);
        }
        return Txt(c, x + w / 2, y + h - 16, 15, kRom[3], 0xFFFFU, 180);
    }
    if (core == 2U)
    {
        const auto* nes = sh->ActiveStateAs<NesVm>();
        (nes && c.Width() == 320 && c.Height() == 240 && c.Stride() == 320)
            ? (void)nes->RenderRgb565({c.MutableRowPixels(0U).data(), 76800U})
            : void();
        Box(c, x, y, sx - x, h, 0x39E7U), Box(c, sx + 160, y, w - sx + x - 160, h, 0x39E7U);
        Box(c, sx, y, 160, sy - y, 0x39E7U), Box(c, sx, sy + 144, 160, y + h - sy - 144, 0x39E7U);
        DrawChrome(c, x, y, w, h, kRom[2], g_ui.paused);
        return E72Renderer::StrokeRoundRect(c, sx - 5, sy - 5, 170, 154, 4,
                                            E72Renderer::C565(0xF7DFU));
    }
    DrawChrome(c, x, y, w, h, kRom[core], g_ui.paused), DrawBezel(c, sx, sy, 160, 144);
    if (const auto* gb = sh->ActiveStateAs<GameBoyVm>();
        core == 1U && gb && sx >= 0 && sy >= 0 && sx + 160 <= c.Width() && sy + 144 <= c.Height())
    {
        auto rd = [gb](int a) noexcept { return gb->ReadByte(static_cast<u16>(a)); };
        const u8 lc = rd(0xFF40), sy0 = rd(0xFF42), sx0 = rd(0xFF43), bgp = rd(0xFF47);
        for (int i = 0; i < 23040; ++i)
        {
            const int x0 = i % 160, y0 = i / 160, mx = (x0 + sx0) & 255, my = (y0 + sy0) & 255;
            const u8 tl = rd(((lc & 8) ? 0x9C00 : 0x9800) + (my >> 3) * 32 + (mx >> 3));
            const int o = ((lc & 16) ? tl : 256 + static_cast<std::int8_t>(tl)) * 16 + (my & 7) * 2;
            const int b0 = (rd(0x8000 + (o & 0x1FFF)) >> (7 - (mx & 7))) & 1;
            const int b1 = (rd(0x8000 + ((o + 1) & 0x1FFF)) >> (7 - (mx & 7))) & 1;
            const u16 px =
                (lc & 129) == 129 ? kDmgPal[(bgp >> ((b0 | (b1 << 1)) * 2)) & 3] : kDmgPal[0];
            c.MutableRowPixels(static_cast<u16>(sy + y0)).data()[sx + x0] = px;
        }
        return;
    }
    Box(c, sx, sy, 160, 144, 0x0841U);
    const auto* c8 = sh->ActiveStateAs<Chip8Vm>();
    for (int i = 0; c8 && i < 2048; ++i)
    {
        const u8 cx = static_cast<u8>(i & 63), cy = static_cast<u8>(i >> 6);
        c8->GetPixel(cx, cy) ? Box(c, sx + 16 + cx * 2, sy + 40 + cy * 2, 2, 2, 0x9DEAU) : void();
    }
}
PixelViewportCallback g_vpCb{DrawEmuRuntime, nullptr};
void LoadCore(DesktopShell& sh, u8 core) noexcept
{
    core %= 4U, sh.SetActiveEmulatorCore(core);
    auto* v0 = core == 0U ? sh.EmplaceActiveState<Chip8Vm>() : nullptr;
    auto* v1 = core == 1U ? sh.EmplaceActiveState<GameBoyVm>() : nullptr;
    auto* v2 = core == 2U ? sh.EmplaceActiveState<NesVm>() : nullptr;
    auto* v3 = core == 3U ? sh.EmplaceActiveState<ZMachineVm>() : nullptr;
    v0 ? ((void)v0->LoadRom(kChip8DemoRom), (void)v0->RunCycles(12U))
       : (v1 ? ((void)v1->LoadRom(kGameBoyDemoRom), (void)v1->RunSteps(4096U))
             : (v2 ? ((void)v2->LoadPrgChr(kNesDemoPrg, kNesDemoChr), (void)v2->RunSteps(3200U))
                   : ((void)v3->LoadStory(kZMachineDemoStory), (void)v3->RunSteps(32U))));
}
} // namespace
void InitEmulatorView(DesktopShell& sh, std::uint64_t) noexcept
{
    g_ui = {}, g_best = {}, std::copy_n(kDgTpl.data(), 325U, g_ui.map.data());
    auto* c = sh.LiveContext();
    (c && c->emulators) ? (void)c->emulators->ScanSystemRoms(EmulatorSystemKind::GameBoy) : void();
    const auto err = foundation::unexpected(foundation::Status{foundation::StatusCode::NotFound});
    const auto s = (c && c->arcadePort)
                       ? native_games::ArcadeSavePersistence::LoadScores(*c->arcadePort)
                       : foundation::Expected<native_games::ArcadeHighScores>{err};
    const auto d = (c && c->dungeonPort)
                       ? roguelike::DungeonSavePersistence::LoadBestRun(*c->dungeonPort)
                       : foundation::Expected<roguelike::DungeonBestRun>{err};
    s ? (g_best.arc = *s, void()) : void(), d ? (g_best.dg = *d, void()) : void(), LoadCore(sh, 0U);
}
void HandleEmulatorInput(DesktopShell& sh, const ShellInputEvent& ev, std::uint64_t) noexcept
{
    auto& u = g_ui;
    const auto k = ev.key;
    const u8 scr = sh.ActiveSubTab() % 4U, c = sh.ActiveEmulatorCore() % 4U;
    const bool arr = k >= ShellKey::Up && k <= ShellKey::Right, ent = k == ShellKey::Enter,
               tab = k == ShellKey::Tab;
    const int d = arr ? (static_cast<int>(k) - 1) : 0;
    auto rst = [&](int f)
    { std::copy_n(kDgTpl.data(), 325U, u.map.data()), u.px = 11, u.py = 8, u.fl = f; };
    const bool bk = k == ShellKey::Back, mn = (k == ShellKey::Char && (ev.ascii | 32) == 'p') ||
                                              (k == ShellKey::Menu && scr != 1U);
    if (bk || mn)
    {
        return bk ? (scr != 1U ? sh.SetActiveSubTab(1U) : sh.ReturnHome())
                  : (k == ShellKey::Menu ? sh.SetActiveSubTab(1U) : (u.paused = !u.paused, void()));
    }
    if (scr == 1U)
    {
        const std::size_t cur = std::min<std::size_t>(sh.ActiveCursor(), 5U);
        if (!ent && k != ShellKey::Menu)
        {
            return tab ? sh.SetActiveSubTab(0U) : StepCursor(sh, k, 6U);
        }
        u.paused = false;
        cur < 2U ? (cur == 0U ? (g_ui = {}, rst(3)) : rst(3)) : LoadCore(sh, kHubCores[cur - 2U]);
        return sh.SetActiveSubTab(cur < 2U ? static_cast<u8>(cur + 2U) : 0U);
    }
    if (scr == 2U)
    {
        u.padX = std::clamp(u.padX + (arr ? kEmuDx[d] * 12 : 0), 4, 230);
        return ent ? (u = {}, rst(3)) : (tab ? sh.SetActiveSubTab(3U) : void());
    }
    if (scr == 3U)
    {
        const int nx = u.px + (arr ? kEmuDx[d] : 0), ny = u.py + (arr ? kEmuDy[d] : 0),
                  dst = ny * 25 + nx;
        const char t = (arr && nx >= 0 && ny >= 0 && nx < 25 && ny < 13) ? u.map.data()[dst] : '#';
        if (arr && t != '#')
        {
            const bool g = t == 'g';
            u.gold += t == '$' ? 25 : (g ? 15 : 0), u.hp = g ? (u.hp > 2 ? u.hp - 2 : 20) : u.hp;
            u.dgLv += g ? 1 : 0, u.map.data()[u.py * 25 + u.px] = '.';
            t == '>' ? rst(u.fl + 1) : (u.map.data()[dst] = '@', u.px = nx, u.py = ny, void());
            return SyncGameBests(sh, false);
        }
        return !arr ? (ent ? rst(3) : (tab ? sh.SetActiveSubTab(1U) : void())) : void();
    }
    if (tab || ent)
    {
        return LoadCore(sh, static_cast<u8>((c + (tab ? 1U : 0U)) % 4U));
    }
    auto* v0 = (arr && c == 0U) ? sh.ActiveStateAs<Chip8Vm>() : nullptr;
    auto* v1 = (arr && c == 1U) ? sh.ActiveStateAs<GameBoyVm>() : nullptr;
    auto* v2 = (arr && c == 2U) ? sh.ActiveStateAs<NesVm>() : nullptr;
    const u16 rg = d >= 2 ? 0xFF43U : 0xFF42U;
    v0 ? v0->SetKeyState(kChip8Arrows[d], true)
       : (v1 ? v1->WriteByte(rg, static_cast<u8>(v1->ReadByte(rg) + ((d & 1) ? 4 : -4)))
             : (v2 ? (v2->SetButton(static_cast<NesButton>(4 + d), true),
                      v2->WritePalette(1U, static_cast<u8>((v2->StepCount() + 17U) & 63U)))
                   : void()));
}
void TickEmulatorView(DesktopShell& sh, std::uint64_t) noexcept
{
    auto& u = g_ui;
    const u8 scr = sh.ActiveSubTab() % 4U, c = sh.ActiveEmulatorCore() % 4U;
    if (u.paused || (scr & 1U) != 0U)
    {
        return;
    }
    if (scr == 2U)
    {
        u.bx = std::clamp(u.bx + u.vx, 6, 294), u.by += u.vy;
        u.vx = (u.bx <= 6 || u.bx >= 294) ? -u.vx : u.vx;
        const bool p = u.vy > 0 && u.by >= 131 && u.by <= 141 && std::abs(u.bx - u.padX - 33) <= 37;
        u.vy = (u.by <= 6 || p) ? -u.vy : u.vy;
        u.lives = u.by > 150 ? (u.lives > 1 ? u.lives - 1 : 3) : u.lives;
        u.by > 150 ? (u.bx = u.padX + 33, u.by = 124, u.vy = -3) : 0;
        const int r = (u.by - 7) / 12, col = (u.bx - 8) / 26;
        const u16 bit = (col >= 0 && col < 11) ? static_cast<u16>(1U << col) : 0U;
        const bool h = r >= 0 && r < 6 && (u.brk[static_cast<std::size_t>(r)] & bit) != 0U;
        h ? (u.brk[static_cast<std::size_t>(r)] &= u16(~bit), u.score += 50,
             SyncGameBests(sh, true))
          : void();
        return (u.vy = h ? -u.vy : u.vy, void());
    }
    auto* v0 = c == 0U ? sh.ActiveStateAs<Chip8Vm>() : nullptr;
    auto* v1 = c == 1U ? sh.ActiveStateAs<GameBoyVm>() : nullptr;
    auto* v2 = c == 2U ? sh.ActiveStateAs<NesVm>() : nullptr;
    auto* v3 = c == 3U ? sh.ActiveStateAs<ZMachineVm>() : nullptr;
    v0   ? ((void)v0->RunCycles(12U), v0->TickTimers())
    : v1 ? (void)v1->RunSteps(8U)
    : v2 ? (void)v2->RunSteps(8U)
         : ((v3 && !v3->HasQuit()) ? (void)v3->RunSteps(4U) : void());
}
void BuildEmulatorViewNodes(const DesktopShell& sh, UiBuilder& b, NodeId body) noexcept
{
    const u8 scr = sh.ActiveSubTab() % 4U;
    auto& tr = b.Tree();
    if (scr == 1U)
    {
        auto* lib = sh.LiveContext() ? sh.LiveContext()->emulators : nullptr;
        const bool live = lib && lib->RomCount() > 0U;
        const std::size_t rows = live ? 2U + std::min<std::size_t>(lib->RomCount(), 4U) : 6U;
        const NodeId list = b.AddNode(body, UiNodeKind::VStack, 0, UiSizeMode::Fill);
        const std::size_t cur = std::min<std::size_t>(sh.ActiveCursor(), rows - 1U);
        tr.Node(list).padX = 3;
        for (std::size_t i = 0U; i < rows; ++i)
        {
            const NodeId row = b.AddNode(list, UiNodeKind::ListRow, 32, UiSizeMode::Fixed);
            auto& n = tr.Node(row);
            n.wMode = UiSizeMode::Fixed, n.fixedW = 305, n.i0 = 0, n.i1 = 1;
            n.icon = E72IconId::Games, n.iconSize = E72IconSize::S24, n.font = E72FontFace::Row17;
            n.flags |= i == cur ? kFlagSelected : kFlagNone;
            const auto* re = (live && i >= 2U) ? lib->RomAt(i - 2U) : nullptr;
            b.SetTexts(row, re ? re->filename.view() : kHub[i],
                       i < 2U ? "Built-in" : (live ? "SD:/roms" : "SD"));
        }
        auto& sb = tr.Node(b.AddAbsolute(body, UiNodeKind::Scrollbar, 311, 25, 6, 190));
        return (sb.i0 = i32(rows), sb.i1 = i32(rows), sb.i2 = 0, void());
    }
    if (scr == 2U || scr == 3U)
    {
        auto& sc = SharedScratch();
        std::array<char, 40U> lb{}, rb{};
        foundation::BufferWriter lw{lb}, rw{rb};
        auto u = [](int v) noexcept { return static_cast<std::uint64_t>(v < 0 ? 0 : v); };
        const char* pfx = scr == 2U ? (g_ui.score < 10000 ? "Score 0" : "Score ") : "HP ";
        lw.write(pfx)
            .write_u64(u(scr == 2U ? g_ui.score : g_ui.hp))
            .write(scr == 2U ? " · Level " : "/20 · Fl ")
            .write_u64(u(scr == 2U ? g_ui.bkLv : g_ui.fl));
        rw.write("Au ").write_u64(u(g_ui.gold)).write(" · Lv ").write_u64(u(g_ui.dgLv));
        (void)sc.labels[0U].assign(lw.view()), (void)sc.labels[1U].assign(rw.view());
        const NodeId h = b.AddNode(body, UiNodeKind::InfoRow, 24, UiSizeMode::Fixed);
        tr.Node(h).flags |= kFlagSelected, tr.Node(h).customColor = scr == 2U ? 0xE146U : 0x10A4U;
        b.SetTexts(h, sc.labels[0U].view(),
                   scr == 2U ? kLv[std::clamp(g_ui.lives, 0, 3)] : sc.labels[1U].view());
    }
    g_vpCb = {scr == 2U ? DrawBreakout : (scr == 3U ? DrawDungeon : DrawEmuRuntime), &sh};
    auto& vn = tr.Node(b.AddNode(body, UiNodeKind::PixelViewport, 0, UiSizeMode::Fill));
    vn.flags |= kFlagAccent, vn.userData = &g_vpCb;
}
} // namespace gbx::apps::desktop_shell::views
