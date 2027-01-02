/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  System Image — LilyGO T-Deck Plus Integration
 * Module: gbx_tdeck_os
 * File:   TDeckShellBridgeCore.cpp
 *
 * Concrete zero-heap VFS/storage adapters for core `DesktopShell` bindings
 * (`files`, `books`, `pim`, `vault`, `emulators`, `arcadeSaves`, `dungeonSaves`).
 * Lifecycle and callbacks live in `TDeckShellBridgeLifecycle.cpp`.
 */

#include "TDeckGamePorts.hpp"
#include "TDeckShellBridge.hpp"

#include <new>

#include "gbx/Applications/BookReader/BookLibraryVfs.hpp"
#include "gbx/Applications/Emulators/EmulatorLiveRuntime.hpp"
#include "gbx/Applications/FileManager/FileBrowserLiveVfs.hpp"
#include "gbx/Applications/NativeGames/ArcadeSavePersistence.hpp"
#include "gbx/Applications/PocketPim/PimStorageSync.hpp"
#include "gbx/Applications/Roguelike/DungeonSavePersistence.hpp"

namespace gbx::system_image
{
namespace detail
{
[[nodiscard]] foundation::Expected<std::size_t>
ReadByteFile(TDeckStorageClock& sc, std::string_view path, std::span<std::uint8_t> out) noexcept
{
    std::size_t n = 0U;
    const auto st = detail::ReadVfsFileHelper(sc, path, out, n);
    return st.is_ok() ? foundation::Expected<std::size_t>{n} : foundation::unexpected(st);
}

foundation::Status ReadVfsFileHelper(TDeckStorageClock& sc, std::string_view path,
                                     std::span<std::uint8_t> outBuf, std::size_t& outBytes) noexcept
{
    const auto caller = VfsStorageFileAdapter::SystemCaller();
    const auto fd = sc.Vfs().Open(path, GBX_OPEN_READ, caller);
    if (!fd.has_value())
    {
        return fd.error();
    }
    const auto n = sc.Vfs().Read(fd.value(), caller.processId, 0ULL, outBuf);
    (void)sc.Vfs().Close(fd.value(), caller.processId);
    if (!n.has_value())
    {
        return n.error();
    }
    outBytes = n.value();
    return foundation::Status::ok();
}

foundation::Status WriteVfsFileHelper(TDeckStorageClock& sc, std::string_view path,
                                      std::span<const std::uint8_t> data) noexcept
{
    const auto caller = VfsStorageFileAdapter::SystemCaller();
    if (const std::size_t slash = path.rfind('/'); slash != std::string_view::npos && slash > 0U)
    {
        const std::string_view parent = path.substr(0U, slash);
        if (parent.rfind('/') > 0U)
        {
            (void)sc.Vfs().Mkdir(parent, caller);
        }
    }
    return sc.Vfs().WriteFileAtomic(path, data, caller);
}

} // namespace detail

namespace
{

namespace fnd = gbx::foundation;
namespace ds = gbx::apps::desktop_shell;
using detail::ReadByteFile;

constexpr std::size_t AlignUp16(std::size_t n) noexcept
{
    return (n + 15U) & ~static_cast<std::size_t>(15U);
}

class VfsFileSystemPort final : public apps::file_manager::IFileSystemPort
{
public:
    explicit VfsFileSystemPort(TDeckStorageClock& sc) noexcept
        : m_sc(sc)
    {
    }
    fnd::Expected<std::size_t>
    ListDirectory(std::string_view dir,
                  std::span<apps::file_manager::VfsRawEntry> out) noexcept override
    {
        const auto caller = VfsStorageFileAdapter::SystemCaller();
        std::size_t count = 0U;
        std::uint64_t cookie = 0ULL;
        while (count < out.size())
        {
            GbxDirectoryEntry e{};
            const auto ok = m_sc.Vfs().ReadDir(dir, cookie, e, caller);
            if (!ok)
                return fnd::unexpected(ok.error());
            if (!*ok)
                break;
            auto& d = out[count++];
            if (!d.name.assign(std::string_view{e.name, e.name_length}))
                return fnd::Status{fnd::StatusCode::PathTooLong};
            d.kind = (e.type == GBX_NODE_DIRECTORY) ? apps::file_manager::FileKind::Directory
                                                    : apps::file_manager::FileKind::RegularFile;
            d.sizeBytes = static_cast<std::uint32_t>(e.size_bytes);
            cookie = e.next_cookie;
        }
        return count;
    }
    fnd::Expected<apps::file_manager::VfsRawEntry> Stat(std::string_view path) noexcept override
    {
        const auto s = m_sc.Vfs().Stat(path, VfsStorageFileAdapter::SystemCaller());
        if (!s.has_value())
        {
            return fnd::unexpected(s.error());
        }
        apps::file_manager::VfsRawEntry r{};
        (void)r.name.assign(fnd::PathView{path}.file_name());
        r.kind = (s->type == GBX_NODE_DIRECTORY) ? apps::file_manager::FileKind::Directory
                                                 : apps::file_manager::FileKind::RegularFile;
        r.sizeBytes = static_cast<std::uint32_t>(s->sizeBytes);
        return r;
    }
    fnd::Status CreateDirectory(std::string_view p) noexcept override
    {
        return m_sc.Vfs().Mkdir(p, VfsStorageFileAdapter::SystemCaller());
    }
    fnd::Status Remove(std::string_view p) noexcept override
    {
        return m_sc.Vfs().Unlink(p, VfsStorageFileAdapter::SystemCaller());
    }
    fnd::Status Rename(std::string_view s, std::string_view d) noexcept override
    {
        return m_sc.Vfs().Rename(s, d, VfsStorageFileAdapter::SystemCaller());
    }
    fnd::Status CopyFile(std::string_view s, std::string_view d,
                         std::span<std::uint8_t> scratch) noexcept override
    {
        return m_sc.Vfs().CopyFileAtomic(s, d, scratch, VfsStorageFileAdapter::SystemCaller());
    }
    fnd::Expected<std::size_t> ReadFile(std::string_view p,
                                        std::span<std::uint8_t> o) noexcept override
    {
        return ReadByteFile(m_sc, p, o);
    }
    fnd::Status WriteFile(std::string_view p, std::span<const std::uint8_t> d) noexcept override
    {
        return detail::WriteVfsFileHelper(m_sc, p, d);
    }

private:
    TDeckStorageClock& m_sc;
};

class VfsBookStoragePort final : public apps::book_reader::IBookStoragePort
{
public:
    explicit VfsBookStoragePort(TDeckStorageClock& sc) noexcept
        : m_sc(sc)
    {
    }
    fnd::Expected<std::size_t>
    ListBooks(std::string_view dir,
              std::span<apps::book_reader::BookCatalogEntry> out) noexcept override
    {
        const auto caller = VfsStorageFileAdapter::SystemCaller();
        std::size_t count = 0U;
        std::uint64_t cookie = 0ULL;
        while (count < out.size())
        {
            GbxDirectoryEntry e{};
            const auto ok = m_sc.Vfs().ReadDir(dir, cookie, e, caller);
            if (!ok)
                return fnd::unexpected(ok.error());
            if (!*ok)
                break;
            if (cookie == e.next_cookie)
                return fnd::unexpected(fnd::Status{fnd::StatusCode::InputOutputError});
            cookie = e.next_cookie;
            const std::string_view name{e.name, e.name_length};
            if (e.type != GBX_NODE_REGULAR_FILE ||
                apps::book_reader::BookXmlStreamer::DetectFormat(name) ==
                    apps::book_reader::BookFormat::Unsupported)
                continue;
            auto& item = out[count];
            if (!item.filename.assign(name) || !item.path.assign(dir) ||
                !item.path.append_char('/') || !item.path.append(name))
                continue;
            item.sizeBytes = static_cast<std::uint32_t>(e.size_bytes);
            ++count;
        }
        return count;
    }
    fnd::Expected<std::size_t> ReadFile(std::string_view p,
                                        std::span<std::uint8_t> o) noexcept override
    {
        return ReadByteFile(m_sc, p, o);
    }
    fnd::Expected<std::size_t> ReadAt(std::string_view path, std::uint64_t offset,
                                      std::span<std::uint8_t> bytes) noexcept override
    {
        const auto caller = VfsStorageFileAdapter::SystemCaller();
        const auto fd = m_sc.Vfs().Open(path, GBX_OPEN_READ, caller);
        if (!fd)
            return fnd::unexpected(fd.error());
        auto result = m_sc.Vfs().Read(*fd, caller.processId, offset, bytes);
        (void)m_sc.Vfs().Close(*fd, caller.processId);
        return result;
    }
    fnd::Status WriteFile(std::string_view p, std::span<const std::uint8_t> d) noexcept override
    {
        return detail::WriteVfsFileHelper(m_sc, p, d);
    }

private:
    TDeckStorageClock& m_sc;
};

class VfsPimStoragePort final : public apps::pocket_pim::IPimStoragePort
{
public:
    explicit VfsPimStoragePort(TDeckStorageClock& sc) noexcept
        : m_sc(sc)
    {
    }
    fnd::Expected<std::size_t> ReadFile(std::string_view p, std::span<char> out) noexcept override
    {
        return ReadByteFile(m_sc, p, {reinterpret_cast<std::uint8_t*>(out.data()), out.size()});
    }
    fnd::Status WriteFile(std::string_view p, std::string_view text) noexcept override
    {
        return detail::WriteVfsFileHelper(
            m_sc, p, {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()});
    }

private:
    TDeckStorageClock& m_sc;
};

} // namespace

struct ShellBridgeCoreState
{
    VfsFileSystemPort filesPort;
    VfsBookStoragePort booksPort;
    games::VfsEmulatorStoragePort emuPort;
    VfsPimStoragePort pimPort;
    games::VfsGameSavePort gameSavesPort;
    games::MixerEmulatorAudioSink emuAudio;

    apps::file_manager::FileBrowserLiveVfs files;
    apps::book_reader::BookLibrarySession books;
    apps::pocket_pim::PimStorageSync pim{};
    apps::security_vault::TotpVaultPersistence vault{};
    apps::security_vault::VaultFileHooks vaultHooks{};
    apps::emulators::EmulatorLiveLibrary emulators;
    apps::native_games::ArcadeSavePersistence arcadeSaves{};
    apps::roguelike::DungeonSavePersistence dungeonSaves{};

    explicit ShellBridgeCoreState(ShellBridgeDeps& d) noexcept
        : filesPort(d.storageClock)
        , booksPort(d.storageClock)
        , emuPort(d)
        , pimPort(d.storageClock)
        , gameSavesPort(d.storageClock)
        , emuAudio(d)
        , files(filesPort)
        , books(booksPort)
        , vaultHooks(detail::MakeVfsVaultHooks(d))
        , emulators(emuPort, &emuAudio)
    {
    }
};

namespace detail
{

std::size_t CoreBridgeRequiredBytes() noexcept
{
    return AlignUp16(sizeof(ShellBridgeCoreState));
}

ShellBridgeCoreState* PlacementInitCoreBridge(std::span<std::uint8_t> arena,
                                              ShellBridgeDeps& deps) noexcept
{
    return (arena.size() >= sizeof(ShellBridgeCoreState)) ? new (arena.data())
                                                                ShellBridgeCoreState(deps)
                                                          : nullptr;
}

void PopulateCoreBridgeContext(ShellBridgeCoreState& core,
                               ds::DesktopShellLiveContext& ctx) noexcept
{
    ctx.files = &core.files;
    ctx.books = &core.books;
    ctx.pim = &core.pim;
    ctx.pimPort = &core.pimPort;
    ctx.vault = &core.vault;
    ctx.vaultHooks = &core.vaultHooks;
    ctx.emulators = &core.emulators;
    ctx.arcadeSaves = &core.arcadeSaves;
    ctx.arcadePort = &core.gameSavesPort;
    ctx.dungeonSaves = &core.dungeonSaves;
    ctx.dungeonPort = &core.gameSavesPort;
}

void DestroyCoreBridge(ShellBridgeCoreState* core) noexcept
{
    if (core != nullptr)
    {
        core->~ShellBridgeCoreState();
    }
}

} // namespace detail
} // namespace gbx::system_image
