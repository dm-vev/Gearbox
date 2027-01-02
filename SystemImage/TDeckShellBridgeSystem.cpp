/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckShellBridgeSystem.cpp
 *
 * Concrete zero-heap adapters for `shell` (VFS + net), `terminal` (USB-CDC
 * serial), `launcher` (`/sd/apps` + `/flash/apps`), and `profiles` (policy
 * target & `/sd/sys/profile.ckpt`).
 */

#include "TDeckShellBridge.hpp"
#include "gbx/Applications/Launcher/LauncherLiveBinding.hpp"
#include "gbx/Applications/Profiles/ProfileLiveBinding.hpp"
#include "gbx/Applications/Shell/ShellLiveBindings.hpp"
#include "gbx/Applications/Terminal/TerminalLiveSession.hpp"
#include <algorithm>
#include <array>
#include <new>
namespace gbx::system_image
{
namespace
{
namespace fnd = gbx::foundation;
namespace ds = gbx::apps::desktop_shell;

constexpr std::size_t AlignUp16(std::size_t n) noexcept
{
    return (n + 15U) & ~static_cast<std::size_t>(15U);
}
[[nodiscard]] fnd::Expected<std::size_t> ReadCharFile(TDeckStorageClock& sc, std::string_view path,
                                                      std::span<char> outText) noexcept
{
    return detail::ReadByteFile(
        sc, path,
        std::span<std::uint8_t>(reinterpret_cast<std::uint8_t*>(outText.data()), outText.size()));
}
[[nodiscard]] fnd::Status WriteCharFile(TDeckStorageClock& sc, std::string_view path,
                                        std::string_view text) noexcept
{
    return detail::WriteVfsFileHelper(
        sc, path,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(text.data()),
                                      text.size()));
}
[[nodiscard]] fnd::Expected<std::size_t> CopyStr(std::string_view s, std::span<char> out) noexcept
{
    if (out.empty() || s.size() >= out.size())
    {
        return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
    }
    std::copy_n(s.data(), s.size(), out.data());
    out[s.size()] = '\0';
    return s.size();
}

class VfsShellPort final : public apps::shell::IShellVfsPort
{
public:
    explicit VfsShellPort(TDeckStorageClock& sc) noexcept
        : m_sc(sc)
    {
    }
    fnd::Expected<std::size_t> ListDirFormatted(std::string_view dir,
                                                std::span<char> out) noexcept override
    {
        fnd::StaticString<256U> buf{};
        const auto caller = VfsStorageFileAdapter::SystemCaller();
        std::uint64_t cookie = 0ULL;
        for (std::size_t i = 0U; i < 32U; ++i)
        {
            GbxDirectoryEntry e{};
            const auto ok = m_sc.Vfs().ReadDir(dir, cookie, e, caller);
            if (!ok.has_value() || !ok.value())
            {
                break;
            }
            (void)buf.append(std::string_view{e.name, e.name_length});
            (void)buf.append((e.type == GBX_NODE_DIRECTORY) ? "/\n" : "\n");
            cookie = e.next_cookie;
        }
        return CopyStr(buf.view(), out);
    }
    fnd::Expected<std::size_t> ReadFile(std::string_view p, std::span<char> o) noexcept override
    {
        return ReadCharFile(m_sc, p, o);
    }
    fnd::Status WriteFile(std::string_view p, std::string_view t) noexcept override
    {
        return WriteCharFile(m_sc, p, t);
    }
    fnd::Status MakeDir(std::string_view p) noexcept override
    {
        return m_sc.Vfs().Mkdir(p, VfsStorageFileAdapter::SystemCaller());
    }
    fnd::Status Remove(std::string_view p) noexcept override
    {
        return m_sc.Vfs().Unlink(p, VfsStorageFileAdapter::SystemCaller());
    }
    fnd::Status Move(std::string_view s, std::string_view d) noexcept override
    {
        return m_sc.Vfs().Rename(s, d, VfsStorageFileAdapter::SystemCaller());
    }
    bool IsDirectory(std::string_view p) const noexcept override
    {
        const auto s = m_sc.Vfs().Stat(p, VfsStorageFileAdapter::SystemCaller());
        return s.has_value() && (s->type == GBX_NODE_DIRECTORY);
    }

private:
    TDeckStorageClock& m_sc;
};
class NetShellPort final : public apps::shell::IShellNetPort
{
public:
    explicit NetShellPort(TDeckBridgeSyncPump& bridge) noexcept
        : m_bridge(bridge)
    {
    }
    fnd::Expected<std::size_t> Ping(std::string_view host, std::span<char> out) noexcept override
    {
        fnd::StaticString<96U> msg{};
        (void)msg.assign(m_bridge.IsWifiConnected() ? "wifi up -> " : "offline: ");
        (void)msg.append(host);
        return CopyStr(msg.view(), out);
    }
    fnd::Expected<std::size_t> WifiCommand(std::string_view /*sub*/, std::string_view /*arg*/,
                                           std::span<char> out) noexcept override
    {
        return CopyStr(m_bridge.IsWifiConnected() ? "wifi: connected\n" : "wifi: idle\n", out);
    }
    fnd::Expected<std::size_t> ResolveDns(std::string_view host,
                                          std::span<char> out) noexcept override
    {
        return CopyStr(host, out);
    }
    fnd::Expected<std::size_t> HttpGet(std::string_view /*url*/,
                                       std::span<char> out) noexcept override
    {
        return CopyStr(m_bridge.EndpointText(), out);
    }

private:
    TDeckBridgeSyncPump& m_bridge;
};

class UsbSerialPort final : public apps::terminal::ITerminalSerialPort
{
public:
    explicit UsbSerialPort(TDeckLiveServices& svc) noexcept
        : m_svc(svc)
    {
    }
    fnd::Status Open(std::uint32_t /*baudRate*/) noexcept override
    {
        if (m_open)
        {
            return fnd::Status::ok();
        }
        m_previous = m_svc.Usb().active_mode();
        if (m_previous == Mode::MassStorageBlockBridge)
        {
            return fnd::StatusCode::DeviceBusy;
        }
        m_open = m_previous == Mode::CompositeConsoleMassStorage ||
                 m_previous == Mode::CdcAcmSerial ||
                 m_svc.Usb().configure_mode(Mode::CdcAcmSerial).is_ok();
        return m_open ? fnd::Status::ok() : fnd::StatusCode::DeviceOffline;
    }
    fnd::Expected<std::size_t> Write(std::span<const char> bytes) noexcept override
    {
        return m_svc.Usb().cdc_write(
            std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(bytes.data()),
                                          bytes.size()),
            fnd::Duration::from_milliseconds(10));
    }
    fnd::Expected<std::size_t> Read(std::span<char> out) noexcept override
    {
        return m_svc.Usb().cdc_read(
            std::span<std::uint8_t>(reinterpret_cast<std::uint8_t*>(out.data()), out.size()),
            fnd::Duration::from_milliseconds(5));
    }
    void Close() noexcept override
    {
        if (m_open && m_svc.Usb().active_mode() == Mode::CdcAcmSerial &&
            m_previous != Mode::CdcAcmSerial)
        {
            (void)m_svc.Usb().configure_mode(m_previous);
        }
        m_open = false;
    }
    bool IsOpen() const noexcept override { return m_open; }

private:
    TDeckLiveServices& m_svc;
    using Mode = hardware::abstract::UsbDeviceMode;
    Mode m_previous{};
    bool m_open{false};
};

class RegistryLauncherPort final : public apps::launcher::ILauncherLivePort
{
public:
    explicit RegistryLauncherPort(TDeckStorageClock& sc) noexcept
        : m_sc(sc)
    {
    }
    fnd::Expected<std::size_t>
    ScanInstalledPackages(std::span<apps::launcher::InstalledAppInfo> out) noexcept override
    {
        constexpr std::array<std::string_view, 2U> kDirs{{"/sd/apps", "/flash/apps"}};
        const auto caller = VfsStorageFileAdapter::SystemCaller();
        std::size_t count = 0U;
        for (const auto dir : kDirs)
        {
            std::uint64_t cookie = 0ULL;
            while (count < out.size())
            {
                GbxDirectoryEntry e{};
                const auto ok = m_sc.Vfs().ReadDir(dir, cookie, e, caller);
                if (!ok.has_value() || !ok.value())
                {
                    break;
                }
                const std::string_view name{e.name, e.name_length};
                if (!name.empty() && name[0] != '.')
                {
                    (void)out[count].appId.assign(name);
                    out[count].unreadCount = 0U;
                    ++count;
                }
                cookie = e.next_cookie;
            }
        }
        return count;
    }
    fnd::Status WriteState(std::string_view p, std::span<const std::uint8_t> d) noexcept override
    {
        return detail::WriteVfsFileHelper(m_sc, p, d);
    }
    fnd::Expected<std::size_t> ReadState(std::string_view p,
                                         std::span<std::uint8_t> o) noexcept override
    {
        return detail::ReadByteFile(m_sc, p, o);
    }

private:
    TDeckStorageClock& m_sc;
};

class HardwareProfilePolicyTarget final : public apps::profiles::IProfilePolicyTarget
{
public:
    HardwareProfilePolicyTarget(TDeckStorageClock& sc, TDeckRadioAudioPump& ra) noexcept
        : m_sc(sc)
        , m_ra(ra)
    {
    }
    fnd::Status ApplyPolicy(const apps::profiles::ProfilePolicy& policy) noexcept override
    {
        const bool muted = !policy.audioAlertsEnabled;
        return m_ra.SetOutputVolume(muted ? 0U : 80U, muted);
    }
    fnd::Status WriteState(std::string_view p, std::span<const std::uint8_t> d) noexcept override
    {
        return detail::WriteVfsFileHelper(m_sc, p, d);
    }
    fnd::Expected<std::size_t> ReadState(std::string_view p,
                                         std::span<std::uint8_t> o) noexcept override
    {
        return detail::ReadByteFile(m_sc, p, o);
    }

private:
    TDeckStorageClock& m_sc;
    TDeckRadioAudioPump& m_ra;
};
} // namespace

struct ShellBridgeSystemState
{
    VfsShellPort shellVfsPort;
    NetShellPort shellNetPort;
    UsbSerialPort serialPort;
    RegistryLauncherPort launcherPort;
    HardwareProfilePolicyTarget profileTarget;
    apps::shell::ShellCommandRunner shellRunner{};
    apps::terminal::Vt100TerminalCore termCore{};
    apps::launcher::LauncherModel launcherModel{};
    apps::profiles::ProfileSwitcherModel profileModel{};
    apps::shell::ShellLiveSession shell;
    apps::terminal::TerminalLiveSession terminal;
    apps::launcher::LauncherLiveBinding launcher;
    apps::profiles::ProfileLiveBinding profiles;
    explicit ShellBridgeSystemState(ShellBridgeDeps& d) noexcept
        : shellVfsPort(d.storageClock)
        , shellNetPort(d.bridgeSync)
        , serialPort(d.services)
        , launcherPort(d.storageClock)
        , profileTarget(d.storageClock, d.radioAudio)
        , shell(shellRunner, &shellVfsPort, &shellNetPort)
        , terminal(termCore, nullptr, &serialPort)
        , launcher(launcherModel, launcherPort)
        , profiles(profileModel, profileTarget)
    {
    }
};
namespace detail
{

std::size_t SystemBridgeRequiredBytes() noexcept
{
    return AlignUp16(sizeof(ShellBridgeSystemState));
}

ShellBridgeSystemState* PlacementInitSystemBridge(std::span<std::uint8_t> arena,
                                                  ShellBridgeDeps& deps) noexcept
{
    return (arena.size() >= sizeof(ShellBridgeSystemState)) ? new (arena.data())
                                                                  ShellBridgeSystemState(deps)
                                                            : nullptr;
}

void PopulateSystemBridgeContext(ShellBridgeSystemState& sys,
                                 ds::DesktopShellLiveContext& ctx) noexcept
{
    ctx.shell = &sys.shell;
    ctx.terminal = &sys.terminal;
    ctx.launcher = &sys.launcher;
    ctx.profiles = &sys.profiles;
}

void DestroySystemBridge(ShellBridgeSystemState* sys) noexcept
{
    if (sys != nullptr)
    {
        sys->terminal.CloseSerialMonitor();
        sys->~ShellBridgeSystemState();
    }
}
void RefreshSystemBridgeState(ShellBridgeSystemState& sys, std::uint64_t nowMs) noexcept
{
    (void)sys.profiles.Tick(nowMs);
}
} // namespace detail
} // namespace gbx::system_image
