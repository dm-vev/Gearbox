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
namespace
{

namespace fnd = gbx::foundation;
namespace ds = gbx::apps::desktop_shell;

constexpr std::size_t AlignUp16(std::size_t n) noexcept
{
    return (n + 15U) & ~static_cast<std::size_t>(15U);
}

[[nodiscard]] fnd::Expected<std::size_t> ReadByteFile(TDeckStorageClock& sc, std::string_view path,
                                                      std::span<std::uint8_t> out) noexcept
{
    std::size_t n = 0U;
    const auto st = detail::ReadVfsFileHelper(sc, path, out, n);
    return st.is_ok() ? fnd::Expected<std::size_t>{n} : fnd::unexpected(st);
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
            if (!ok.has_value() || !ok.value())
            {
                break;
            }
            auto& d = out[count++];
            (void)d.name.assign(std::string_view{e.name, e.name_length});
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
        const auto n = ReadByteFile(m_sc, s, scratch);
        return n.has_value() ? detail::WriteVfsFileHelper(m_sc, d, scratch.subspan(0U, n.value()))
                             : n.error();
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
            if (!ok.has_value() || !ok.value())
            {
                break;
            }
            if (e.type != GBX_NODE_DIRECTORY)
            {
                auto& b = out[count++];
                const std::string_view name{e.name, e.name_length};
                (void)b.filename.assign(name);
                (void)b.path.assign(dir);
                (void)b.path.append_char('/');
                (void)b.path.append(name);
                b.sizeBytes = static_cast<std::uint32_t>(e.size_bytes);
            }
            cookie = e.next_cookie;
        }
        return count;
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

class VfsEmulatorStoragePort final : public apps::emulators::IEmulatorStoragePort
{
public:
    explicit VfsEmulatorStoragePort(TDeckStorageClock& sc) noexcept
        : m_sc(sc)
    {
    }
    fnd::Expected<std::size_t>
    ListRoms(std::string_view dir,
             std::span<apps::emulators::RomCatalogEntry> out) noexcept override
    {
        const auto caller = VfsStorageFileAdapter::SystemCaller();
        std::size_t count = 0U;
        std::uint64_t cookie = 0ULL;
        while (count < out.size())
        {
            GbxDirectoryEntry e{};
            const auto ok = m_sc.Vfs().ReadDir(dir, cookie, e, caller);
            if (!ok.has_value() || !ok.value())
            {
                break;
            }
            if (e.type != GBX_NODE_DIRECTORY)
            {
                auto& r = out[count++];
                const std::string_view name{e.name, e.name_length};
                (void)r.filename.assign(name);
                (void)r.path.assign(dir);
                (void)r.path.append_char('/');
                (void)r.path.append(name);
                r.sizeBytes = static_cast<std::uint32_t>(e.size_bytes);
            }
            cookie = e.next_cookie;
        }
        return count;
    }
    fnd::Expected<std::size_t> ReadBinary(std::string_view p,
                                          std::span<std::uint8_t> o) noexcept override
    {
        return ReadByteFile(m_sc, p, o);
    }
    fnd::Status WriteBinary(std::string_view p, std::span<const std::uint8_t> d) noexcept override
    {
        return detail::WriteVfsFileHelper(m_sc, p, d);
    }

private:
    TDeckStorageClock& m_sc;
};

class MixerEmulatorAudioSink final : public apps::emulators::IEmulatorAudioSink
{
public:
    explicit MixerEmulatorAudioSink(TDeckLiveServices& svc) noexcept
        : m_svc(svc)
    {
    }
    fnd::Status SubmitPcmSamples(std::span<const std::int16_t> samples,
                                 std::uint32_t /*rateHz*/) noexcept override
    {
        const auto w = m_svc.AudioOut().write_samples(samples);
        return w.has_value() ? fnd::Status::ok() : w.error();
    }

private:
    TDeckLiveServices& m_svc;
};

} // namespace

struct ShellBridgeCoreState
{
    VfsFileSystemPort filesPort;
    VfsBookStoragePort booksPort;
    VfsEmulatorStoragePort emuPort;
    MixerEmulatorAudioSink emuAudio;

    apps::file_manager::FileBrowserLiveVfs files;
    apps::book_reader::BookLibrarySession books;
    apps::pocket_pim::PimStorageSync pim{};
    apps::security_vault::TotpVaultPersistence vault{};
    apps::emulators::EmulatorLiveLibrary emulators;
    apps::native_games::ArcadeSavePersistence arcadeSaves{};
    apps::roguelike::DungeonSavePersistence dungeonSaves{};

    explicit ShellBridgeCoreState(ShellBridgeDeps& d) noexcept
        : filesPort(d.storageClock)
        , booksPort(d.storageClock)
        , emuPort(d.storageClock)
        , emuAudio(d.services)
        , files(filesPort)
        , books(booksPort)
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
    ctx.vault = &core.vault;
    ctx.emulators = &core.emulators;
    ctx.arcadeSaves = &core.arcadeSaves;
    ctx.dungeonSaves = &core.dungeonSaves;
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
