// Synthetic USB EP0 enumeration, raw CDC rings and display checks.
#pragma once
void CheckCdcTraffic(ui_apps::DesktopShell& shell, hr::Esp32S3UsbModeController& usb) noexcept
{
    auto& session = *shell.LiveContext()->terminal;
    auto& screen = session.Screen();
    using K = ui_apps::ShellKey;
    const auto key = [&](K k, char ch = 0) { shell.HandleInput({k, ch, true}, 1001U); };
    Check(!session.SerialReady() && !session.SendInput("A"), "No fake CDC connection");
    std::array<std::uint8_t, 8> setup{0, 9, 1};
    std::array<std::uint8_t, 64> ep0{};
    std::size_t len{};
    bool stall{};
    Check(usb.ProcessEp0Setup(setup, ep0, len, stall) && !stall, "USB configured");
    auto& cdc = usb.CdcSerial();
    cdc.SetControlLineState(1U);
    Check(session.SerialReady(), "CDC ready");
    const auto push = [&](std::string_view bytes)
    {
        Check(cdc.PushHostRxBytes({reinterpret_cast<const std::uint8_t*>(bytes.data()),
                                   bytes.size()}) == bytes.size(),
              "RX injection");
        shell.Tick(1002U);
    };
    push("\x1b[2J\x1b[1;3");
    push("2mX\xd0");
    push("\x96\x1b[0m");
    const auto cell = screen.GetCell(0, 0);
    Check(screen.ReadLineUtf8() == "XЖ" && cell && cell->IsBold() &&
              cell->GetColor() == gbx::apps::terminal::AnsiColor::Green,
          "One ANSI/UTF8 parse across ticks");
    key(K::Char, 'q');
    key(K::Backspace);
    key(K::Enter);
    std::array<std::uint8_t, 256> tx{};
    Check(cdc.PopHostTxBytes(tx) == 4 && std::memcmp(tx.data(), "q\x7f\r\n", 4) == 0 &&
              screen.ReadLineUtf8() == "XЖ",
          "Keyboard TX without fake echo");
    const auto fill = cdc.Write(std::span{tx}.first(255));
    key(K::Enter);
    key(K::Char, 'B');
    Check(fill && *fill == 255 && cdc.PopHostTxBytes(tx) == 256 && tx.back() == '\r',
          "Partial CRLF written");
    shell.Tick(1003);
    Check(cdc.PopHostTxBytes(tx) == 2 && tx[0] == '\n' && tx[1] == 'B',
          "Short and zero writes retried in order");
    key(K::Menu);
    key(K::Down);
    key(K::Enter);
    Check(screen.ReadLineUtf8().empty() && screen.GetTotalLines() == 1, "Menu clear");
    push("ping\r\n");
    Check(screen.ReadLineUtf8(1) == "ping" && !cdc.PopHostTxBytes(tx),
          "No CDC command interpreter");
    cdc.SetControlLineState(0);
    key(K::Char, '!');
    Check(!cdc.PopHostTxBytes(tx) && screen.ReadLineUtf8().empty(),
          "Detached writes fail visibly without echo");
    cdc.SetControlLineState(1);
}

void CheckTerminalView(ui_apps::DesktopShell& shell) noexcept
{
    using K = ui_apps::ShellKey;
    auto& session = *shell.LiveContext()->terminal;
    auto& screen = session.Screen();
    const auto key = [&](K k) { shell.HandleInput({k, 0, true}, 1010U); };
    const auto pixels = [&]()
    {
        auto fb = sys::detail::ResolveSystemPsramWorkspace()->FramebufferPixels();
        shell.Render(fb);
        return std::count(fb.begin(), fb.end(), 0x6F2CU);
    };
    screen.WriteUtf8("\x1b[2J\x1b[32mWWWWWW\x1b[0m");
    const auto small = pixels();
    key(K::Menu);
    key(K::Enter);
    Check(pixels() > small && screen.Columns() == 24 && screen.VisibleRows() == 7,
          "Large glyphs and geometry");
    screen.WriteUtf8("1234567890123456789");
    Check(screen.GetTotalLines() == 2, "Large wrap");
    key(K::Menu);
    key(K::Enter);
    Check(screen.Columns() == 46 && screen.VisibleRows() == 14 && screen.GetTotalLines() == 1 &&
              screen.ReadLineUtf8() == "WWWWWW1234567890123456789",
          "Compact reflow");
    for (unsigned i = 0; i < 40; ++i)
        screen.WriteUtf8("row\n");
    key(K::Up);
    screen.WriteUtf8("next\n");
    Check(screen.GetScrollOffset() == 2, "Live scroll anchored");
    screen.ScrollBy(99);
    Check(screen.GetScrollOffset() == 18, "Viewport clamp");
    key(K::Menu);
    key(K::Down);
    key(K::Down);
    key(K::Enter);
    Check(!screen.GetScrollOffset(), "Menu end");
    Check(!session.SelectSerial(true).is_ok() && session.SerialReady(),
          "Unmapped UART preserves CDC");
}

void CheckUart(ui_apps::DesktopShell& shell) noexcept
{
    struct Uart final : gbx::apps::terminal::ITerminalSerialPort
    {
        bool opened{}, sent{}, received{};
        fnd::Status Open(std::uint32_t baud) noexcept override
        {
            opened = baud == 115200;
            return opened ? fnd::StatusCode::Ok : fnd::StatusCode::InvalidArgument;
        }
        bool IsOpen() const noexcept override { return opened; }
        void Close() noexcept override { opened = false; }
        fnd::Expected<std::size_t> Read(std::span<char> dest) noexcept override
        {
            if (!sent || received || dest.empty())
                return 0U;
            dest[0] = 'R';
            received = true;
            return 1U;
        }
        fnd::Expected<std::size_t> Write(std::span<const char> input) noexcept override
        {
            sent = input.size() == 1 && input.front() == 'U';
            return input.size();
        }
    } uart;
    auto& session = *shell.LiveContext()->terminal;
    session.BindUart(&uart);
    session.Screen().ClearScreen();
    using K = ui_apps::ShellKey;
    shell.HandleInput({K::Menu, 0, true}, 1020);
    shell.HandleInput({K::Up, 0, true}, 1020);
    shell.HandleInput({K::Enter, 0, true}, 1020);
    shell.HandleInput({K::Char, 'U', true}, 1020);
    shell.Tick(1021);
    Check(session.UsingUart() && uart.opened && uart.sent && session.Screen().ReadLineUtf8() == "R",
          "UART lease, keyboard TX, RX and display");
    Check(session.SelectSerial(false).is_ok() && !uart.opened && !session.UsingUart(),
          "Return to USB closes UART");
    session.BindUart(nullptr);
}
