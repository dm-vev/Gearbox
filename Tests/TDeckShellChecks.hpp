// Synthetic Core 0 tests. Match actual packet fields from the Wi-Fi TX queue.
#pragma once
#include "TDeckWifiChecks.hpp"

using LiveShell = gbx::apps::shell::ShellLiveSession;
using ShellCode = fnd::StatusCode;
using ShellRadio = hr::Esp32S3WifiBlobBridge;
using ShellOut = std::array<char, 512>;

void CheckOfflineShell(ui_apps::DesktopShellLiveContext& live) noexcept
{
    ShellOut out{};
    auto& shell = *live.shell;
    for (auto cmd : {"ping test.invalid", "dns test.invalid", "http http://test.invalid/"})
    {
        auto n = shell.ExecuteLive(cmd, out);
        Check(!n && n.error().code() == ShellCode::DeviceOffline && !shell.Pending(),
              "Offline probe");
    }
    for (auto cmd : {"status", "ifconfig", "wifi"})
        Check(shell.ExecuteLive(cmd, out) &&
                  std::string_view{out.data()}.find("disconnected") != std::string_view::npos,
              "No stale address");
    Check(shell.ExecuteLive("wifi scan", out) &&
              std::string_view{out.data()}.starts_with("No cached"),
          "Empty scan cache");
    Check(!shell.ExecuteLive("wifi nonsense", out) && !shell.ExecuteLive("dns", out) &&
              !shell.ExecuteLive("http https://test.invalid", out) &&
              !shell.ExecuteLive("status bad", out),
          "Unsupported commands do not report success");
    Check(shell.ExecuteLive("ps", out) &&
              std::string_view{out.data()}.find("network_manager") != std::string_view::npos,
          "Executor daemon names");
    Check(shell.ExecuteLive("free", out) && std::string_view{out.data()}.starts_with("sram_free="),
          "Runtime memory telemetry");
    Check(shell.Runner().HistoryPrev() == "free", "Live history");
    gbx::apps::shell::ShellCommandRunner runner;
    LiveShell missing{runner};
    Check(!missing.ExecuteLive("ls /sd", out) && !missing.ExecuteLive("ps", out) &&
              !missing.ExecuteLive("free", out) && !missing.ExecuteLive("ping test.invalid", out),
          "No demo fallthrough");
}

void BeginProbe(LiveShell& sh, std::string_view cmd) noexcept
{
    ShellOut out{};
    const auto n = sh.ExecuteLive(cmd, out);
    Check(!n && n.error().code() == ShellCode::WouldBlock && sh.Pending(), "Operation pending");
}

void CheckShellPing(sys::TDeckRuntimeAssembly& assembly, ShellRadio& radio, LiveShell& sh) noexcept
{
    ShellOut out{};
    Check(sh.ExecuteLive("ifconfig", out) &&
              std::string_view{out.data()}.find(kLanIp.format().view()) != std::string_view::npos,
          "ifconfig displays lease");
    // VerifyWifiLinkEndToEnd changes the signal from -52 to -71 dBm after DHCP.
    Check(radio.RssiDbm() == -71 && sh.ExecuteLive("wifi status", out) &&
              std::string_view{out.data()}.find("-71 dBm") != std::string_view::npos,
          "Shell displays the refreshed RSSI after gateway resolution");
    Check(sh.ExecuteLive("status", out) &&
              std::string_view{out.data()}.find("bridge offline") != std::string_view::npos,
          "TCP established is not bridge authentication");
    std::array<std::uint8_t, 1536> wire{};
    while (radio.PopLoopbackTxForTest(wire))
    {
    }
    BeginProbe(sh, "ping 203.0.113.5");
    const auto size = radio.PopLoopbackTxForTest(wire);
    Check(size == 42 && wire[23] == 1, "Real ICMP request");
    auto request = net::BareMetalNetif::DecodeIcmpEcho({wire.data() + 34, 8});
    if (!request)
    {
        Check(false, "Wire echo decode");
        return;
    }
    const net::Ipv4Address remote{203, 0, 113, 5};
    request->type = net::IcmpEchoPacket::kTypeEchoReply;
    std::array<std::uint8_t, 8> reply{};
    const auto send = [&]() noexcept
    {
        Check(net::BareMetalNetif::EncodeIcmpEcho(*request, reply).has_value(), "ICMP reply");
        InjectIpv4(radio, net::IpProtocol::Icmp, remote, kLanIp, reply);
    };
    ++request->sequence;
    send();
    assembly.WifiLink()->Tick(671, 0, false);
    Check(!sh.Poll(out) && sh.Pending(), "Wrong sequence ignored");
    --request->sequence;
    send();
    assembly.WifiLink()->Tick(673, 0, false);
    Check(sh.Poll(out) && std::string_view{out.data()}.find("time=3 ms") != std::string_view::npos,
          "RTT from matching response");
}

void CheckShellDns(sys::TDeckRuntimeAssembly& a, ShellRadio& radio, LiveShell& sh,
                   ui_apps::DesktopShellLiveContext& live) noexcept
{
    ShellOut out{};
    BeginProbe(sh, "dns example.test");
    std::array<std::uint8_t, 1536> tx{};
    const auto n = radio.PopLoopbackTxForTest(tx);
    if (n < 54 || tx[23] != 17)
    {
        Check(false, "DNS packet");
        return;
    }
    const auto id = fnd::read_big_endian_u16(tx.data() + 42);
    const auto port = fnd::read_big_endian_u16(tx.data() + 34);
    const auto dns = a.WifiLink()->Lease().dnsServerIp;
    std::array<net::DnsWireAnswer, 1> answers{};
    (void)answers[0].name.assign("example.test");
    answers[0].ipv4 = {203, 0, 113, 5};
    std::array<std::uint8_t, 240> buf{}, udp{};
    const auto send = [&](std::uint16_t query) noexcept
    {
        const auto len =
            net::DnsWireCodec::EncodeResponse(query, net::DnsWireCodec::kFlagResponse,
                                              "example.test", net::DnsRecordType::A, answers, buf);
        if (!len)
        {
            Check(false, "DNS response");
            return;
        }
        const auto bytes =
            net::BareMetalNetif::EncodeUdp(dns, kLanIp, {53, port, {buf.data(), *len}}, udp);
        if (!bytes)
        {
            Check(false, "DNS datagram");
            return;
        }
        InjectIpv4(radio, net::IpProtocol::Udp, dns, kLanIp, {udp.data(), *bytes});
        a.WifiLink()->Tick(674, 0, false);
        a.ShellBridge()->RefreshLiveStatus(live, 674);
    };
    send(static_cast<std::uint16_t>(id + 1U));
    Check(!sh.Poll(out) && sh.Pending(), "Unrelated DNS response ignored");
    send(id);
    Check(sh.Poll(out) && std::string_view{out.data()} == "203.0.113.5\n", "DNS A record");
}

void CheckShellHttp(sys::TDeckRuntimeAssembly& a, ShellRadio& radio, LiveShell& sh) noexcept
{
    ShellOut out{};
    BeginProbe(sh, "http http://203.0.113.5:8080/info");
    std::array<std::uint8_t, 1536> tx{};
    const auto n = radio.PopLoopbackTxForTest(tx);
    if (n < 54 || tx[23] != 6)
    {
        Check(false, "HTTP SYN");
        return;
    }
    const net::Ipv4Address remote{203, 0, 113, 5};
    const auto port = fnd::read_big_endian_u16(tx.data() + 34);
    auto ack = fnd::read_big_endian_u32(tx.data() + 38) + 1U;
    const auto send = [&](std::uint32_t seq, std::uint8_t flags, std::string_view data) noexcept
    {
        std::array<std::uint8_t, 220> seg{};
        net::TcpSegment rep{8080, port, seq, ack, flags};
        rep.payload = {reinterpret_cast<const std::uint8_t*>(data.data()), data.size()};
        const auto bytes = net::BareMetalTcpConnection::EncodeSegment(remote, kLanIp, rep, seg);
        if (!bytes)
        {
            Check(false, "HTTP response segment");
            return;
        }
        InjectIpv4(radio, net::IpProtocol::Tcp, remote, kLanIp, {seg.data(), *bytes});
        a.WifiLink()->Tick(675, 0, false);
    };
    using Flags = net::TcpFlags;
    send(100, Flags::kSyn | Flags::kAck, "");
    Check(radio.PopLoopbackTxForTest(tx) == 54U, "Shell TCP ACK");
    const auto sent = radio.PopLoopbackTxForTest(tx);
    Check(sent > 54U && std::string_view{reinterpret_cast<const char*>(tx.data() + 54), sent - 54U}
                            .starts_with("GET /info HTTP/1.0\r\nHost: 203.0.113.5:8080\r\n"),
          "Actual HTTP GET for requested path");
    if (sent <= 54U)
        return;
    ack += static_cast<std::uint32_t>(sent - 54U);
    send(101, Flags::kAck, "HTTP/1.");
    send(101, Flags::kAck, "HTTP/1.");
    Check(!sh.Poll(out) && sh.Pending(), "Wait for complete HTTP status");
    send(108, Flags::kAck | Flags::kFin, "0 404 Not Found\r\n\r\n");
    Check(sh.Poll(out) && std::string_view{out.data()} == "HTTP/1.0 404 Not Found\n",
          "Fragmented HTTP error status, retransmit ignored");
    Check(a.BridgeSync()->Tcp().State() == net::TcpState::Established &&
              a.WifiLink()->TcpSegmentsForwarded() == 1U,
          "Bridge TCP remains independent");
}

void CheckShellUi(sys::TDeckRuntimeAssembly& a, ui_apps::DesktopShell& ui) noexcept
{
    const auto key = [&](Key k, char c = 0) { ui.HandleInput({k, c, true}, 680); };
    const auto run = [&](std::string_view text)
    {
        for (char c : text)
            key(Key::Char, c);
        key(Key::Enter);
    };
    ui.OpenApp(ui_apps::ActiveAppId::Shell, 680);
    auto* ctx = ui.LiveContext();
    auto& shell = *ctx->shell;
    run("uptime");
    run("ping 203.0.113.5");
    Check(ui.NeedsContinuousTick() && shell.Pending(), "Shell drives pending operations");
    key(Key::Menu);
    key(Key::Down);
    key(Key::Enter);
    Check(!shell.Pending(), "Cancel pending probe");
    run("ping 203.0.113.5");
    Check(shell.Pending(), "Timeout starts with request in flight");
    a.ShellBridge()->RefreshLiveStatus(*ctx, 8700U);
    ui.Tick(8700U);
    Check(!ui.NeedsContinuousTick() && !shell.Pending(), "Timeout consumed by view");
    run("clear");
    run("echo size");
    const auto frame = sys::detail::ResolveSystemPsramWorkspace()->FramebufferPixels();
    const auto render = [&]()
    {
        ui.Render(frame);
        return fnd::Crc32::Compute(
            {reinterpret_cast<const std::uint8_t*>(frame.data()), frame.size_bytes()});
    };
    const auto before = render();
    key(Key::Menu);
    for (int i = 0; i < 3; ++i)
        key(Key::Down);
    key(Key::Enter);
    Check(before != render(), "Shell font changes pixels");
    run("ping 203.0.113.5");
    ui.ReturnHome();
    Check(!shell.Pending(), "Leaving shell cancels pending work");
}

void CheckShellStorage(sys::TDeckStorageClock& clock, LiveShell& shell) noexcept
{
    ShellOut out{};
    std::array<std::uint8_t, 513> data{};
    data.fill('x');
    Check(shell.SaveLog("test log").is_ok() && shell.ExecuteLive("cat /sd/logs/shell.log", out) &&
              std::string_view{out.data(), 8} == "test log",
          "Actual log contents persisted");
    Check(sys::detail::WriteVfsFileHelper(clock, "/sd/test.txt", data).is_ok(), "Write large file");
    Check(shell.ExecuteLive("touch /sd/test.txt", out).has_value(), "Touch existing");
    const auto cp = shell.ExecuteLive("cp /sd/test.txt /sd/partial.txt", out);
    Check(!cp && cp.error().code() == ShellCode::BufferTooSmall &&
              !shell.ExecuteLive("cat /sd/partial.txt", out),
          "Reject oversized copy without truncation");
    Check(shell.ExecuteLive("rm /sd/test.txt", out).has_value(), "Remove temporary file");
    Check(shell.ExecuteLive("touch /sd/new.txt", out).has_value() &&
              shell.ExecuteLive("rm /sd/new.txt", out).has_value(),
          "Create empty file");
}

void CheckShellIntegration(sys::TDeckRuntimeAssembly& assembly, ui_apps::DesktopShell& ui,
                           ShellRadio& service, sys::TDeckStorageClock& clock) noexcept
{
    auto& liveCtx = *ui.LiveContext();
    CheckOfflineShell(liveCtx);
    CheckShellStorage(clock, *liveCtx.shell);
    VerifyWifiLinkEndToEnd(assembly, service);
    CheckShellPing(assembly, service, *liveCtx.shell);
    CheckShellDns(assembly, service, *liveCtx.shell, liveCtx);
    CheckShellHttp(assembly, service, *liveCtx.shell);
    std::array<std::uint8_t, 1536> tx{};
    // Consume TCP acknowledgments and the local FIN before the next operation.
    while (service.PopLoopbackTxForTest(tx))
    {
    }
    CheckShellUi(assembly, ui);
    while (service.PopLoopbackTxForTest(tx))
    {
    }
    ShellOut out{};
    BeginProbe(*liveCtx.shell, "ping 203.0.113.5");
    assembly.ShellBridge()->RefreshLiveStatus(liveCtx, 8700U);
    auto timeout = liveCtx.shell->Poll(out);
    Check(!timeout && timeout.error().code() == ShellCode::TimedOut, "Missing reply is a timeout");
    while (service.PopLoopbackTxForTest(tx))
    {
    }
    BeginProbe(*liveCtx.shell, "ping 203.0.113.5");
    VerifyReconnect(assembly, liveCtx, service, clock);
    ShellOut reply{};
    auto lost = liveCtx.shell->Poll(reply);
    Check(!lost && lost.error().code() == ShellCode::DeviceOffline, "Link loss cancels operation");
}
