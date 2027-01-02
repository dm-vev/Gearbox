// Host controller coverage. Included inside the networking test namespace.
#pragma once

void TestDiscovery() noexcept
{
    WifiProfileVault vault{};
    WifiBurstFsm fsm{};
    BareMetalNetif netif{};
    WifiNetworkController ctrl{fsm, vault, netif};
    WifiScanFixture scan{};
    scan.size = 4U;
    for (std::uint8_t i = 0; i < 4; ++i)
    {
        auto& ap = scan.entries[i];
        ap.bssid.octets[5] = i;
        (void)ap.ssid.assign(i == 0 || i == 2 ? "first" : "second");
        ap.rssi_dbm = static_cast<std::int8_t>(-80 + i * 10);
    }
    scan.entries[3].channel = 15;
    CHECK_NET(ctrl.BeginScan(scan.Provider(), 1).is_ok());
    CHECK_NET(ctrl.BeginScan(scan.Provider(), 2).code() == StatusCode::Busy);
    CHECK_NET(ctrl.PollScan(3).code() == StatusCode::WouldBlock && vault.ScanResults().empty());
    scan.ready = true;
    CHECK_NET(ctrl.PollScan(4).is_ok() && vault.ScanResults().size() == 2U &&
              vault.ScanResults()[0].ssid.view() == "first" &&
              vault.ScanResults()[0].rssi_dbm == -60 && vault.ScanResults()[1].rssi_dbm == -70 &&
              scan.finishes == 1U && fsm.ActiveLeaseCount() == 0U);
    scan.size = 0;
    CHECK_NET(ctrl.BeginScan(scan.Provider(), 5).is_ok() && ctrl.PollScan(6).is_ok() &&
              vault.ScanResults().empty());
    scan.size = 1;
    scan.fail = true;
    CHECK_NET(ctrl.BeginScan(scan.Provider(), 7).is_ok() &&
              ctrl.PollScan(8).code() == StatusCode::HardwareFault && vault.ScanResults().empty());
    scan.ready = false;
    CHECK_NET(ctrl.BeginScan(scan.Provider(), 10).is_ok() &&
              ctrl.PollScan(5010).code() == StatusCode::TimedOut && !ctrl.Scanning());
    CHECK_NET(ctrl.BeginScan(scan.Provider(), 5011).is_ok());
    fsm.SetAirplaneMode(true, 5012);
    CHECK_NET(ctrl.PollScan(5013).code() == StatusCode::DeviceOffline && scan.finishes == 5U);
    CHECK_NET(ctrl.BeginScan(scan.Provider(), 5014).code() == StatusCode::DeviceOffline);
}
