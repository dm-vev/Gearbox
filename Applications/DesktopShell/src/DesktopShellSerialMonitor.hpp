// Layer: Applications. The active view owns the serial lease and the resize scratch.
#pragma once
#include "gbx/Api/Graphics/GlyphAtlas.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellViews.hpp"
#include "gbx/Applications/Terminal/TerminalLiveSession.hpp"

namespace gbx::apps::desktop_shell::views
{
struct TerminalView
{
    using Core = terminal::Vt100TerminalCore;
    using Tab = terminal::TerminalTab;
    using K = ShellKey;
    using Canvas = api::graphics::Rgb565Canvas;
    using Atlas = api::graphics::GlyphAtlas;
    Core demo{}, scratch{};
    terminal::TerminalLiveSession* session{};
    api::user_interface::tree::PixelViewportCallback callback{Draw, this};
    bool live{}, large{}, menu{};
    unsigned choice{};
    std::string_view notice{};
    static constexpr std::array<std::string_view, 7> Options{
        "Font size", "Clear buffer", "Scroll to end", "Send Ctrl+C",
        "Send Esc",  "USB-CDC",      "External UART"};

    Core& Screen() noexcept { return session ? session->Screen() : demo; }
    const Core& Screen() const noexcept { return session ? session->Screen() : demo; }

    void Resize() noexcept { Screen().SetViewport(large ? 24U : 46U, large ? 7U : 14U, scratch); }

    void Activate(DesktopShellLiveContext* ctx) noexcept
    {
        live = ctx != nullptr;
        session = ctx ? ctx->terminal : nullptr;
        if (!live)
            demo.WriteUtf8(
                "\x1b[32mgbx@tdeck\x1b[0m:~$ uname -a\nGearbox6 bare-metal ESP32-S3\n$ ");
        else
        {
            Screen().SetActiveTab(Tab::UartMonitor);
            if (!session || !session->OpenSerialMonitor().is_ok())
                notice = "Serial unavailable";
        }
        Resize();
    }

    ~TerminalView() noexcept
    {
        if (session)
            session->CloseSerialMonitor();
    }

    void Send(std::string_view bytes) noexcept
    {
        if (!session)
        {
            notice = "Serial unavailable";
            return;
        }
        const auto n = session->SendInput(bytes);
        notice = n && *n == bytes.size() ? "" : "TX failed";
    }

    void HandleMenu(K k) noexcept
    {
        if (k == K::Up || k == K::Down)
        {
            choice = static_cast<unsigned>((choice + (k == K::Up ? Options.size() - 1U : 1U)) %
                                           Options.size());
            return;
        }
        if (k == K::Back || k == K::Menu)
        {
            menu = false;
            return;
        }
        if (k != K::Enter)
            return;
        menu = false;
        notice = {};
        if (choice == 0)
        {
            large = !large;
            Resize();
        }
        else if (choice == 1)
            Screen().ClearScreen();
        else if (choice == 2)
            Screen().ScrollBy(-static_cast<int>(Core::kRows));
        else if (choice == 3 || choice == 4)
            Send(choice == 3 ? "\x03" : "\x1b");
        else if (!session || !session->SelectSerial(choice == 6).is_ok())
            notice = choice == 6 ? "UART unavailable" : "USB unavailable";
    }

    void Input(DesktopShell& sh, const ShellInputEvent& ev) noexcept
    {
        auto& screen = Screen();
        const auto k = ev.key;
        if (menu)
            return HandleMenu(k);
        if (k == K::Back)
            return sh.ReturnHome();
        if (k == K::Menu)
        {
            menu = true;
            choice = 0;
            return;
        }
        if (k == K::Tab)
        {
            notice = {};
            if (session)
                session->CycleTab(1);
            else
                screen.SetActiveTab(
                    static_cast<Tab>((static_cast<unsigned>(screen.GetActiveTab()) + 1U) % 3U));
        }
        else if (k == K::Up || k == K::Down)
            screen.ScrollBy(k == K::Up ? 1 : -1);
        else if (!live)
        {
            if (k == K::Char)
                screen.WriteUtf8({&ev.ascii, 1U});
            else if (k == K::Enter)
                screen.WriteUtf8("\n$ ");
            else if (k == K::Backspace)
                screen.WriteUtf8("\b");
        }
        else if (screen.GetActiveTab() == Tab::LocalShell)
        {
            if (k == K::Enter)
                sh.OpenApp(ActiveAppId::Shell, sh.LastNowMs());
        }
        else if (k == K::Char)
            Send({&ev.ascii, 1U});
        else if (k == K::Enter)
            Send("\r\n");
        else if (k == K::Backspace)
            Send("\x7f");
        else if (k == K::Left || k == K::Right)
            Send(k == K::Left ? "\x1b[D" : "\x1b[C");
    }

    void Tick(DesktopShell& sh) noexcept
    {
        if (!session)
            return;
        std::array<char, 128> rx{};
        for (unsigned i = 0; i < 4U; ++i)
        {
            const auto n = session->PollReceive(rx);
            if (!n)
            {
                if (n.error().code() != foundation::StatusCode::WouldBlock && notice.empty())
                {
                    notice = "Serial I/O error";
                    sh.MarkDirty();
                }
                break;
            }
            if (!*n)
                break;
            if (notice == "Serial I/O error")
                notice = {};
            sh.MarkDirty();
        }
    }

    static void Draw(const void* ctx, Canvas& canvas, std::int32_t x, std::int32_t y,
                     std::int32_t w, std::int32_t h) noexcept
    {
        using api::graphics::e72::E72Renderer;
        const auto& view = *static_cast<const TerminalView*>(ctx);
        const auto& core = view.Screen();
        E72Renderer::FillRect(canvas, x, y, w, h, E72Renderer::C565(0x1082U));
        const auto tab = core.GetActiveTab();
        std::string_view msg = view.notice;
        if (msg.empty() && view.live)
        {
            if (tab == Tab::LocalShell)
                msg = "Enter: open local Shell";
            else if (tab == Tab::SshSession)
                msg = "SSH unavailable";
            else if (!view.session || !view.session->SerialReady())
                msg = "Waiting for serial host";
        }
        if (!msg.empty())
            Atlas::DrawText(canvas, x + 8, y + 2, msg, E72Renderer::C565(0xFDC7U));
        if (view.live && tab != Tab::UartMonitor)
            return;
        const std::uint8_t scale = view.large ? 2U : 1U;
        const auto off = core.GetScrollOffset();
        const auto count =
            std::min(core.VisibleRows(), std::min(core.GetTotalLines(), Core::kRows) - off);
        constexpr std::uint16_t palette[]{0xE71C, 0xF9A6, 0x6F2C, 0xFDC7,
                                          0x7CFF, 0xF81F, 0x07FF, 0x94B2};
        for (std::size_t r = 0; r < count; ++r)
        {
            const auto row = y + 13 + static_cast<int>(r) * 10 * scale;
            for (std::size_t col = 0; col < core.Columns(); ++col)
            {
                const auto cell = core.GetCell(off + count - 1U - r, col);
                if (!cell || cell->GetGlyph() == U' ')
                    continue;
                const auto color =
                    E72Renderer::C565(palette[static_cast<unsigned>(cell->GetColor())]);
                const auto px = x + 10 + static_cast<int>(col) * 6 * scale;
                Atlas::DrawGlyph(canvas, px, row, cell->GetGlyph(), color, scale);
                if (cell->IsBold())
                    Atlas::DrawGlyph(canvas, px + 1, row, cell->GetGlyph(), color, scale);
            }
        }
    }
};
} // namespace gbx::apps::desktop_shell::views
