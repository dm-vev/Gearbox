// Layer: System Image. Read current link, service and process snapshots on Core 0.
#include "TDeckDaemonExecutor.hpp"
#include "TDeckShellNetwork.hpp"
#include "TDeckWifiLinkPump.hpp"

namespace gbx::system_image
{
namespace fnd = foundation;
using Code = fnd::StatusCode;
namespace
{
fnd::Expected<std::size_t> Written(const fnd::BufferWriter& writer) noexcept
{
    if (writer.truncated())
        return fnd::unexpected(fnd::Status{Code::BufferTooSmall});
    return writer.size();
}
} // namespace

void NetShellPort::WriteProcesses(fnd::BufferWriter& w) const noexcept
{
    auto& exec = *m_deps.executor;
    w.write("PID Service / application\n");
    for (std::size_t i = 0; i < TDeckDaemonExecutor::kDaemonCount; ++i)
    {
        const auto id = static_cast<DaemonId>(i);
        const auto snap = exec.QueryDaemon(id);
        if (snap && snap->mode != DaemonExecMode::Stopped)
            w.write_u64(snap->processId).write(" ").write(exec.CanonicalDaemonName(id)).write("\n");
    }
    for (std::size_t i = 0; i < TDeckDaemonExecutor::kMaxAppSlots; ++i)
    {
        const auto* app = exec.ApplicationAt(i);
        if (app && app->state != AppSlotState::Empty)
            w.write_u64(app->processId)
                .write(" ")
                .write(app->appId.view())
                .write(app->state == AppSlotState::Suspended ? " (suspended)\n" : "\n");
    }
}

NetShellPort::Result NetShellPort::Query(std::string_view cmd, Output out) noexcept
{
    fnd::BufferWriter w{out};
    if (cmd == "ps")
    {
        if (!m_deps.executor)
            return fnd::unexpected(fnd::Status{Code::NotSupported});
        WriteProcesses(w);
    }
    else if (cmd == "ifconfig")
    {
        auto* link = m_deps.wifi;
        if (!link || !link->IsDhcpBound())
            w.write("wlan0 disconnected (no lease)\n");
        else
        {
            const auto& lease = link->Lease();
            w.write("wlan0 ")
                .write(lease.offeredIp.format().view())
                .write("\nmask ")
                .write(lease.subnetMask.format().view())
                .write("\ngateway ")
                .write(lease.routerIp.format().view())
                .write("\ndns ")
                .write(lease.dnsServerIp.is_unspecified() ? "unavailable"
                                                          : lease.dnsServerIp.format().view())
                .write("\nRX ")
                .write_u64(link->RxFramesProcessed())
                .write(" TX ")
                .write_u64(link->TxFramesSent())
                .write("\n");
        }
    }
    else if (cmd == "status")
    {
        const auto s = m_deps.bridgeSync.StatusSnapshot();
        w.write(Online() ? "wifi connected\n" : "wifi disconnected\n")
            .write(s.bridgeConnected ? "bridge connected " : "bridge offline ")
            .write(s.endpoint.view())
            .write("\noutbox ")
            .write_u64(s.pendingOutbox)
            .write("\n");
    }
    else if (cmd == "free")
    {
        if (!m_deps.context)
            return fnd::unexpected(fnd::Status{Code::NotSupported});
        const auto& t = m_deps.context->telemetry;
        for (auto usage : {t.dram, t.psram})
        {
            w.write(w.size() ? " psram_free=" : "sram_free=");
            if (usage.totalBytes && usage.usedBytes <= usage.totalBytes)
                w.write_u64(usage.totalBytes - usage.usedBytes);
            else
                w.write("unavailable");
        }
        w.write("\n");
    }
    else
        return fnd::unexpected(fnd::Status{Code::NotSupported});
    return Written(w);
}

NetShellPort::Result NetShellPort::WifiCommand(std::string_view sub, std::string_view arg,
                                               Output out) noexcept
{
    if (!arg.empty())
        return fnd::unexpected(fnd::Status{Code::InvalidArgument});
    fnd::BufferWriter w{out};
    auto* link = m_deps.wifi;
    auto& vault = m_deps.services.WifiVault();
    if (sub == "status")
    {
        if (Online())
            w.write("wifi connected ")
                .write(link->Ssid())
                .write(" ")
                .write_i64(m_deps.bridgeSync.StatusSnapshot().wifiRssiDbm)
                .write(" dBm\n");
        else if (!link || link->Phase() == WifiLinkPhase::Idle)
            w.write("wifi disconnected\n");
        else
            w.write("wifi disconnected (connecting)\n");
    }
    else if (sub == "scan")
    {
        const auto entries = vault.ScanResults();
        if (entries.empty())
            w.write("No cached scan results\n");
        else
            w.write("Cached scan results\n");
        for (const auto& entry : entries)
        {
            if (w.size() + 64U >= out.size())
            {
                w.write("...\n");
                break;
            }
            w.write(entry.ssid.empty() ? "<hidden>" : entry.ssid.view())
                .write(" ch")
                .write_u64(entry.channel)
                .write(" ")
                .write_i64(entry.rssi_dbm)
                .write(" dBm\n");
        }
    }
    else if (sub == "profiles")
        w.write("Vault profiles ").write_u64(vault.ProfileCount()).write("\n");
    else if (sub == "off" || sub == "disconnect" || sub == "on" || sub == "connect")
    {
        if (!link)
            return fnd::unexpected(fnd::Status{Code::DeviceOffline});
        const bool enable = sub == "on" || sub == "connect";
        const auto st = link->SetEnabled(enable, m_deps.bridgeSync.NowMs());
        if (!st.is_ok())
            return fnd::unexpected(st);
        w.write(enable ? "Wi-Fi enabled\n" : "Wi-Fi stopped\n");
    }
    else
        return fnd::unexpected(fnd::Status{Code::InvalidArgument});
    return Written(w);
}
} // namespace gbx::system_image
