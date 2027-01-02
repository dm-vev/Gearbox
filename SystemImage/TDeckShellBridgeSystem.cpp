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

#include "TDeckRuntimeAssembly.hpp"
#include "TDeckShellNetwork.hpp"
#include "gbx/Applications/Launcher/LauncherLiveBinding.hpp"
#include "gbx/Applications/Profiles/ProfileLiveBinding.hpp"
#include "gbx/Applications/Shell/ShellLiveBindings.hpp"
#include "gbx/Applications/Terminal/TerminalLiveSession.hpp"
#include <algorithm>
#include <array>
#include <new>
#if defined(__XTENSA__)
extern "C"
{
    extern std::uint32_t _data_start, _bss_end, _core0_stack_bottom, _stack_top;
}
#endif
namespace gbx::system_image
{
namespace
{
namespace fnd = gbx::foundation;
namespace ds = gbx::apps::desktop_shell;
[[nodiscard]] fnd::Expected<std::size_t> CopyStr(std::string_view s, std::span<char> out) noexcept
{
    if (s.size() >= out.size())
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
            if (!ok)
                return fnd::unexpected(ok.error());
            if (!ok.value())
            {
                break;
            }
            if (!buf.append(std::string_view{e.name, e.name_length}) ||
                !buf.append(e.type == GBX_NODE_DIRECTORY ? "/\n" : "\n"))
                return fnd::unexpected(fnd::Status{fnd::StatusCode::BufferTooSmall});
            cookie = e.next_cookie;
        }
        return CopyStr(buf.view(), out);
    }
    fnd::Expected<std::size_t> ReadFile(std::string_view p, std::span<char> o) noexcept override
    {
        return detail::ReadByteFile(m_sc, p, {reinterpret_cast<std::uint8_t*>(o.data()), o.size()});
    }
    fnd::Status WriteFile(std::string_view p, std::string_view t) noexcept override
    {
        return detail::WriteVfsFileHelper(
            m_sc, p, {reinterpret_cast<const std::uint8_t*>(t.data()), t.size()});
    }
    fnd::Status Touch(std::string_view path) noexcept override
    {
        const auto meta = m_sc.Vfs().Stat(path, VfsStorageFileAdapter::SystemCaller());
        if (meta)
            return meta->type == GBX_NODE_DIRECTORY ? fnd::StatusCode::IsDirectory
                                                    : fnd::StatusCode::Ok;
        return meta.error().code() == fnd::StatusCode::NotFound ? WriteFile(path, "")
                                                                : meta.error();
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
class UsbSerialPort final : public apps::terminal::ITerminalSerialPort
{
public:
    explicit UsbSerialPort(TDeckLiveServices& svc) noexcept
        : m_svc(svc)
    {
    }
    fnd::Status Open(std::uint32_t baudRate) noexcept override
    {
        if (!baudRate)
            return fnd::StatusCode::InvalidArgument;
        if (IsOpen())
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
        if (!Ready())
            return fnd::unexpected(fnd::Status{fnd::StatusCode::DeviceOffline});
        return m_svc.Usb().cdc_write(
            std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(bytes.data()),
                                          bytes.size()),
            fnd::Duration::from_milliseconds(10));
    }
    fnd::Expected<std::size_t> Read(std::span<char> out) noexcept override
    {
        if (!IsOpen())
            return fnd::unexpected(fnd::Status{fnd::StatusCode::DeviceOffline});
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
    bool IsOpen() const noexcept override
    {
        const auto mode = m_svc.Usb().active_mode();
        return m_open && (mode == Mode::CdcAcmSerial || mode == Mode::CompositeConsoleMassStorage);
    }
    bool Ready() const noexcept override
    {
        return IsOpen() && m_svc.Usb().IsConfigured() && m_svc.Usb().is_cdc_terminal_connected();
    }
    std::uint32_t BaudRate() const noexcept override { return m_svc.Usb().cdc_host_baud_rate(); }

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
    apps::shell::ShellLiveSession shell{shellRunner, &shellVfsPort, &shellNetPort};
    apps::terminal::TerminalLiveSession terminal{termCore, nullptr, &serialPort};
    apps::launcher::LauncherLiveBinding launcher{launcherModel, launcherPort};
    apps::profiles::ProfileLiveBinding profiles{profileModel, profileTarget};
    explicit ShellBridgeSystemState(ShellBridgeDeps& d) noexcept
        : shellVfsPort(d.storageClock)
        , shellNetPort(d)
        , serialPort(d.services)
        , launcherPort(d.storageClock)
        , profileTarget(d.storageClock, d.radioAudio)
    {
    }
};
void TDeckRuntimeAssembly::RefreshTelemetry(std::uint64_t nowMs) noexcept
{
    if (!m_liveCtx || nowMs < m_nextTelemetryMs)
    {
        return;
    }
    m_nextTelemetryMs = nowMs + 1000U;
    auto& current = m_liveCtx->telemetry;
    auto sample = current;
    ReadStorageTelemetry(sample);
    const auto pool = m_psramPool->Stats();
    constexpr auto page = kernel::memory::PsramPoolManager::kPageSizeBytes;
    sample.psram = {pool.usedPages * page, pool.totalPages * page};
#if defined(__XTENSA__)
    const auto start = reinterpret_cast<std::uintptr_t>(&_data_start);
    const auto bottom = reinterpret_cast<std::uintptr_t>(&_core0_stack_bottom);
    sample.dram = {reinterpret_cast<std::uintptr_t>(&_bss_end) - start, bottom - start};
    std::uintptr_t sp{};
    asm volatile("mov %0, a1" : "=a"(sp));
    sample.stackFreeBytes = sp >= bottom && sp <= reinterpret_cast<std::uintptr_t>(&_stack_top)
                                ? sp - bottom
                                : UINT32_MAX;
#endif
    m_liveCtx->commsDirty |= current != sample;
    current = sample;
}
namespace detail
{
std::size_t SystemBridgeRequiredBytes() noexcept
{
    return (sizeof(ShellBridgeSystemState) + 15U) & ~std::size_t{15U};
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
    sys.shellRunner.SetUptimeMs(nowMs);
    sys.shellNetPort.Tick(nowMs);
    (void)sys.profiles.Tick(nowMs);
}
} // namespace detail
} // namespace gbx::system_image
