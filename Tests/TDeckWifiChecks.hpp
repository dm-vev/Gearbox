// Layer: Verification — synthetic Ethernet, DHCP, ARP and runtime credential checks.
#pragma once

void InjectEth(hr::Esp32S3WifiBlobBridge& r, net::EtherType t,
               std::span<const std::uint8_t> pl) noexcept
{
    std::array<std::uint8_t, 512U> eth{};
    const auto n = net::BareMetalNetif::EncodeEthernetFrame(kMeMac, kGwMac, t, pl, eth);
    Check(n.has_value() && r.InjectRxFrameForTest({eth.data(), *n}), "Injected ETH");
}
void InjectIpv4(hr::Esp32S3WifiBlobBridge& r, net::IpProtocol proto, net::Ipv4Address src,
                net::Ipv4Address dst, std::span<const std::uint8_t> l4) noexcept
{
    net::Ipv4Header ih{};
    ih.protocol = proto;
    ih.srcIp = src;
    ih.dstIp = dst;
    std::array<std::uint8_t, 440U> ip{};
    const auto n = net::BareMetalNetif::EncodeIpv4Packet(ih, l4, ip);
    Check(n.has_value(), "Encoded IPv4");
    InjectEth(r, net::EtherType::Ipv4, {ip.data(), *n});
}
void InjectDhcp(hr::Esp32S3WifiBlobBridge& r, std::uint32_t xid, std::uint8_t type) noexcept
{
    std::array<std::uint8_t, 280U> bp{2U, 1U, 6U};
    fnd::write_big_endian_u32(bp.data() + 4U, xid);
    std::memcpy(bp.data() + 16U, kLanIp.octets().data(), 4U);
    std::memcpy(bp.data() + 28U, r.StaMac().data(), 6U);
    const std::uint8_t opts[32]{99U,  130U, 83U, 99U, 53U,  1U,   type, 1U, 4U, 255U, 255U,
                                255U, 0U,   3U,  4U,  192U, 168U, 1U,   1U, 6U, 4U,   1U,
                                1U,   1U,   1U,  54U, 4U,   192U, 168U, 1U, 1U, 255U};
    std::memcpy(bp.data() + 236U, opts, 32U);
    std::array<std::uint8_t, 360U> udp{};
    const net::Ipv4Address bcast{255U, 255U, 255U, 255U};
    const auto n =
        net::BareMetalNetif::EncodeUdp(kLanGw, bcast, {67U, 68U, {bp.data(), 268U}}, udp);
    InjectIpv4(r, net::IpProtocol::Udp, kLanGw, bcast, {udp.data(), *n});
}
void VerifyWifiLinkEndToEnd(sys::TDeckRuntimeAssembly& a, hr::Esp32S3WifiBlobBridge& r) noexcept
{
    auto* lnk = a.WifiLink();
    Check(lnk != nullptr && lnk->Phase() != sys::WifiLinkPhase::Idle, "WifiLink armed");
    r.MarkStaConnected(true, -52);
    a.TickCore0(610ULL);
    std::array<std::uint8_t, 1536U> tx{};
    Check(r.PopLoopbackTxForTest(tx) > 240U && lnk->Phase() == sys::WifiLinkPhase::DhcpDiscover,
          "DHCP DISCOVER TX");
    const std::uint32_t xid = fnd::read_big_endian_u32(tx.data() + 46U);
    InjectDhcp(r, xid, net::BareMetalDhcpClient::kMsgOffer);
    a.TickCore0(620ULL);
    Check(r.PopLoopbackTxForTest(tx) > 240U && lnk->Phase() == sys::WifiLinkPhase::DhcpRequest,
          "DHCP REQUEST TX");
    InjectDhcp(r, xid, net::BareMetalDhcpClient::kMsgAck);
    a.TickCore0(630ULL);
    Check(lnk->IsDhcpBound() && lnk->Phase() == sys::WifiLinkPhase::ResolvingGateway &&
              lnk->ArpRequestsSent() >= 1U && r.PopLoopbackTxForTest(tx) == 42U,
          "DHCP Bound + ARP req TX");
    std::array<std::uint8_t, 28U> aw{};
    const net::ArpPacket rep{net::ArpPacket::kOpReply, kGwMac, kLanGw, kMeMac, kLanIp};
    InjectEth(r, net::EtherType::Arp, {aw.data(), *net::BareMetalNetif::EncodeArp(rep, aw)});
    r.MarkStaConnected(true, -71);
    a.TickCore0(640ULL);
    Check(a.BridgeSync()->StatusSnapshot().wifiRssiDbm == -71, "Measured link RSSI published");
    Check(lnk->HasGatewayMac() && lnk->Phase() == sys::WifiLinkPhase::Ready &&
              a.BridgeSync()->IsWifiConnected() &&
              a.BridgeSync()->QueueAiPrompt(1U, 0U, "ping", 650ULL).is_ok(),
          "WifiLink Ready + AI queued");
    a.TickCore0(660ULL);
    Check(r.PopLoopbackTxForTest(tx) >= 54U && tx[12] == 0x08U && tx[13] == 0x00U && tx[23] == 6U,
          "L2 TCP SYN TX");
    const net::TcpSegment sa{8443U, fnd::read_big_endian_u16(tx.data() + 34U), 0x2222U,
                             fnd::read_big_endian_u32(tx.data() + 38U) + 1U,
                             net::TcpFlags::kSyn | net::TcpFlags::kAck};
    std::array<std::uint8_t, 20U> sw{};
    InjectIpv4(r, net::IpProtocol::Tcp, kSrvIp, kLanIp,
               {sw.data(), *net::BareMetalTcpConnection::EncodeSegment(kSrvIp, kLanIp, sa, sw)});
    a.TickCore0(670ULL);
    Check(lnk->TcpSegmentsForwarded() == 1U && r.PopLoopbackTxForTest(tx) >= 54U &&
              a.BridgeSync()->Tcp().State() == net::TcpState::Established,
          "L2 TCP SYN-ACK -> Established + ACK TX");
}

ui_apps::LiveSettingsSnapshot SyntheticWifi() noexcept
{
    ui_apps::LiveSettingsSnapshot snap{};
    for (unsigned i = 0; i < 32U; ++i)
    {
        (void)snap.wifiSsid.append_char('a');
        (void)snap.wifiPassword.append("7b");
    }
    (void)snap.bridgeToken.append_unsigned(12345U);
    Check(snap.pins.Enroll("1357", "97531"), "Enroll Wi-Fi fixture PINs");
    snap.oobeCompleted = true;
    return snap;
}

void VerifyReconnect(sys::TDeckRuntimeAssembly& assembly, ui_apps::DesktopShellLiveContext& live,
                     hr::Esp32S3WifiBlobBridge& radio, sys::TDeckStorageClock& clock) noexcept
{
    auto snap = SyntheticWifi();
    auto* link = assembly.WifiLink();
    Check(radio.ConfiguredSsid() == snap.wifiSsid.view() &&
              radio.ConfiguredPassphrase() == snap.wifiPassword.view(),
          "Full-width Wi-Fi credentials at STA");
    (void)snap.theme.assign("silver");
    live.persistSettings(live.hostCtx, snap);
    Check(live.settingsSaved && link->HasGatewayMac() &&
              assembly.BridgeSync()->Tcp().State() == net::TcpState::Established,
          "Unchanged credentials preserve link");
    Check(!link->ConfigureWifi("bad", "short").is_ok() &&
              !link->ConfigureWifi(
                       "bad",
                       std::string_view(
                           "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"))
                   .is_ok(),
          "Reject invalid key lengths");
    (void)snap.wifiPassword.assign("short");
    live.persistSettings(live.hostCtx, snap);
    Check(!live.settingsSaved && link->HasGatewayMac(),
          "Rejected save cannot reset the active link");
    (void)snap.wifiPassword.assign("synthetic-change");
    live.persistSettings(live.hostCtx, snap);
    assembly.TickCore0(700U);
    Check(live.settingsSaved && !link->HasGatewayMac() && !link->IsDhcpBound() &&
              assembly.BridgeSync()->Tcp().State() == net::TcpState::Closed &&
              link->Phase() == sys::WifiLinkPhase::DhcpDiscover &&
              radio.ConfiguredPassphrase() == snap.wifiPassword.view(),
          "Same SSID rekey resets TCP/ARP/DHCP");
    snap.wifiPassword.clear();
    (void)snap.wifiSsid.assign("Open-fixture");
    live.persistSettings(live.hostCtx, snap);
    assembly.TickCore0(710U);
    namespace sb = gbx::environment::settings_broker_service;
    const auto* profile = clock.Settings().FindWifiProfile(snap.wifiSsid.view());
    Check(profile && profile->security == sb::WifiSecurityMode::Open &&
              radio.ConfiguredPassphrase().empty() &&
              radio.ConfiguredSsid() == snap.wifiSsid.view(),
          "Open STA");
    snap.wifiSsid.clear();
    live.persistSettings(live.hostCtx, snap);
    assembly.TickCore0(720U);
    Check(!radio.IsStaConnected() && link->Phase() == sys::WifiLinkPhase::Idle,
          "Explicit offline disconnect");
    sb::PersistentSettingsRepository empty{};
    Check(empty.Store().Set(sb::SettingsScope::System, "wifi.ssid", "Missing").is_ok() &&
              !link->LoadFromSettings(empty),
          "Missing profile never starts open STA");
}

void VerifyCustomEntry(ui_apps::DesktopShell& shell) noexcept
{
    using K = ui_apps::ShellKey;
    const auto key = [&](K k, char c = 0) noexcept { shell.HandleInput({k, c, true}, 800U); };
    shell.StartOobe(750U);
    key(K::Enter);
    key(K::Char, 'x');
    key(K::Back);
    key(K::Enter);
    Check(shell.Security().m_oobe.m_ssidDraft.empty(), "Back cancels SSID");
    key(K::Char, 'x');
    key(K::Char, 'y');
    key(K::Backspace);
    key(K::Tab);
    key(K::Char, '1');
    auto frame = sys::detail::ResolveSystemPsramWorkspace()->FramebufferPixels();
    shell.Render(frame);
    const auto pixelHash = [&]() noexcept
    {
        return fnd::Crc32::Compute(
            {reinterpret_cast<const std::uint8_t*>(frame.data()), frame.size_bytes()});
    };
    const auto masked = pixelHash();
    key(K::Backspace);
    key(K::Char, '2');
    shell.Render(frame);
    Check(masked == pixelHash(), "Equal-length keys render identically");
    key(K::Enter);
    Check(shell.Security().m_oobe.m_wifiInvalid, "Reject short passphrase");
    for (int i = 1; i < 64; ++i)
    {
        key(K::Char, 'a');
    }
    key(K::Enter);
    Check(shell.BuildSettingsSnapshot().wifiPassword.size() == 64U &&
              shell.BuildSettingsSnapshot().wifiSsid.view() == "x",
          "Custom Wi-Fi editor and backspace");
    key(K::Back);
}

void VerifySetup(ui_apps::DesktopShell& shell, ui_apps::DesktopShellLiveContext& live,
                 sys::TDeckLiveServices& svc, sys::TDeckRuntimeAssembly& a) noexcept
{
    using K = ui_apps::ShellKey;
    const auto key = [&](K k, char c = 0) noexcept { shell.HandleInput({k, c, true}, 800U); };
    VerifyCustomEntry(shell);
    Check(live.wifiScanRequested, "Back to picker refreshes discovery");
    a.TickCore0(799U);
    Check(live.wifiScanFailed && live.wifiScan.empty(),
          "Missing host radio yields no fake entries");
    WifiScanFixture scan{};
    hr::WifiApRecord record{};
    record.channel = 6;
    record.rssi = -63;
    (void)std::memcpy(record.ssid.data(), "Test-open", 9U);
    Check(sys::TDeckWifiLinkPump::DecodeAccessPoint(record, scan.entries[0]).is_ok(),
          "Decode station AP");
    scan.size = 1U;
    scan.ready = true;
    Check(svc.WifiController().BeginScan(scan.Provider(), 800U).is_ok(), "Start discovery");
    a.TickCore0(800U);
    Check(live.wifiScan.size() == 1U && live.wifiScan[0].rssi_dbm == -63 &&
              live.wifiScan[0].security_mode == net::WifiSecurityMode::Open,
          "AP metadata reaches picker");
    key(K::Down);
    key(K::Enter);
    key(K::Enter);
    svc.WifiVault().ClearScanResults();
    a.TickCore0(810U);
    Check(shell.BuildSettingsSnapshot().wifiSsid.view() == "Test-open" &&
              shell.BuildSettingsSnapshot().wifiPassword.empty(),
          "Scan selection clears previous key");
    key(K::Down);
    key(K::Enter);
    Check(shell.BuildSettingsSnapshot().loraRegion == 1U && live.radio.region == 1U,
          "Apply OOBE US915");
    key(K::Down);
    key(K::Enter);
    Check(shell.LiveClock().tzOffsetMinutes == 0, "Apply UTC live");
    for (char c : std::string_view{"2468"})
    {
        key(K::Char, c);
    }
    key(K::Enter);
    for (char c : std::string_view{"98765"})
    {
        key(K::Char, c);
    }
    key(K::Enter);
    key(K::Enter);
    key(K::Enter);
    Check(!shell.IsOobeActive() && live.settingsSaved, "Complete OOBE");
}

void VerifySavedSetup(ui_apps::DesktopShell& shell, ui_apps::DesktopShellLiveContext& live,
                      sys::TDeckStorageClock& clock) noexcept
{
    namespace sb = gbx::environment::settings_broker_service;
    sb::PersistentSettingsRepository reload{};
    auto completed = [&]() noexcept
    {
        const auto flag = reload.Store().Get(sb::SettingsScope::System, "sys.oobe_done");
        return flag.has_value() && *flag == "1";
    };
    Check(reload.LoadFlashState(clock.Storage()).is_ok() && completed() &&
              reload.FindWifiProfile("Test-open") &&
              clock.Clock().TimeZone().total_offset_minutes() == 0,
          "OOBE and Wi-Fi profile on flash");
    sb::WallClockManager restored{};
    Check(restored.BootRestore(clock.Storage(), nullptr).is_ok() &&
              restored.TimeZone().total_offset_minutes() == 0,
          "Cold boot restores clock without RTC");
    auto invalid = shell.BuildSettingsSnapshot();
    Check(invalid.pins.panicEnabled && invalid.unlockPin.empty() && invalid.panicPin.empty(),
          "Setup publishes both verifiers without plaintext PINs");
    invalid.pins.panic = invalid.pins.unlock;
    Check(!sys::detail::SavePersistedSettingsSnapshot(clock, live, invalid),
          "Persistence rejects equal PINs");
    shell.StartWifiPicker(820U);
    Check(live.wifiScanRequested && shell.BuildSettingsSnapshot().oobeCompleted,
          "Settings reuses scan");
    shell.HandleInput({ui_apps::ShellKey::Back, 0, true}, 830U);
    Check(shell.ViewMode() == ui_apps::ShellViewMode::MainMenu &&
              shell.BuildSettingsSnapshot().oobeCompleted &&
              shell.BuildSettingsSnapshot().wifiSsid.view() == "Test-open",
          "Cancel Settings preserves profile");
    shell.ReturnHome();
}
