// Gearbox6 OS - discovery requests run on the same Core 0 loop as STA and DHCP.
#pragma once

#include "TDeckShellBridge.hpp"
#include "TDeckWifiLinkPump.hpp"

namespace gbx::system_image::detail
{
inline void RefreshWifiDiscovery(ShellBridgeDeps& deps,
                                 apps::desktop_shell::DesktopShellLiveContext& ctx,
                                 std::uint64_t nowMs) noexcept
{
    auto& controller = deps.services.WifiController();
    const bool wasScanning = ctx.wifiScanning;
    const bool requested = ctx.wifiScanRequested;
    if (ctx.wifiScanCancel)
    {
        controller.CancelScan(nowMs);
        ctx.wifiScanCancel = false;
    }
    if (requested)
    {
        ctx.wifiScanRequested = false;
        if (!controller.Scanning())
        {
            const auto provider = deps.wifi ? deps.wifi->ScanProvider()
                                            : environment::network_manager::WifiScanProvider{};
            ctx.wifiScanFailed = !controller.BeginScan(provider, nowMs).is_ok();
        }
    }
    if (controller.Scanning())
    {
        const auto result = controller.PollScan(nowMs);
        ctx.wifiScanFailed = !result.is_ok() && result.code() != foundation::StatusCode::WouldBlock;
    }
    ctx.wifiScanning = controller.Scanning();
    ctx.wifiScan = deps.services.WifiVault().ScanResults();
    ctx.commsDirty |= requested || wasScanning != ctx.wifiScanning;
}
} // namespace gbx::system_image::detail
