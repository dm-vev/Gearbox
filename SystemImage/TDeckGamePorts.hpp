/*
 * Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
 * Layer: System Image — LilyGO T-Deck Plus Integration | Module: gbx_tdeck_os
 * File: TDeckGamePorts.hpp
 */
#pragma once

#include "TDeckShellBridge.hpp"
#include "gbx/Applications/Emulators/EmulatorLiveRuntime.hpp"
#include "gbx/Applications/NativeGames/ArcadeSavePersistence.hpp"
#include "gbx/Applications/Roguelike/DungeonSavePersistence.hpp"
#include "gbx/Kernel/MemoryManagement/PsramPoolManager.hpp"

namespace gbx::system_image
{
namespace games
{
using namespace apps::emulators;
using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;

[[nodiscard]] inline Status WriteSaveFile(TDeckStorageClock& sc, std::string_view path,
                                          std::span<const std::uint8_t> data) noexcept
{
    const auto caller = VfsStorageFileAdapter::SystemCaller();
    const auto st = sc.Vfs().Mkdir("/sd/saves", caller);
    if (!st && st.code() != StatusCode::AlreadyExists)
    {
        return st;
    }
    return detail::WriteVfsFileHelper(sc, path, data);
}

[[nodiscard]] inline Expected<std::size_t> ReadFile(TDeckStorageClock& sc, std::string_view path,
                                                    std::span<std::uint8_t> dst) noexcept
{
    const auto stat = sc.Vfs().Stat(path, VfsStorageFileAdapter::SystemCaller());
    if (!stat)
    {
        return foundation::unexpected(stat.error());
    }
    if (stat->sizeBytes > dst.size())
    {
        return foundation::unexpected(Status{StatusCode::BufferTooSmall});
    }
    const auto n = detail::ReadByteFile(sc, path, dst);
    if (n && *n != stat->sizeBytes)
    {
        return foundation::unexpected(Status{StatusCode::InputOutputError});
    }
    return n;
}

class VfsEmulatorStoragePort final : public IEmulatorStoragePort
{
public:
    explicit VfsEmulatorStoragePort(ShellBridgeDeps& deps) noexcept
        : m_deps(deps)
    {
    }
    ~VfsEmulatorStoragePort() noexcept override { ReleaseWorkspace(); }
    [[nodiscard]] Expected<std::size_t> ListRoms(std::string_view dir,
                                                 std::span<RomCatalogEntry> out) noexcept override
    {
        std::uint64_t cookie = 0;
        return ListPage(dir, out, cookie);
    }
    [[nodiscard]] Expected<std::size_t> ListPage(std::string_view dir,
                                                 std::span<RomCatalogEntry> out,
                                                 std::uint64_t& cookie) noexcept override
    {
        const auto caller = VfsStorageFileAdapter::SystemCaller();
        std::size_t count = 0;
        for (;;)
        {
            GbxDirectoryEntry e{};
            const auto more = m_deps.storageClock.Vfs().ReadDir(dir, cookie, e, caller);
            if (!more)
            {
                return foundation::unexpected(more.error());
            }
            if (!*more)
            {
                cookie = 0;
                return count;
            }
            if (e.next_cookie == cookie)
            {
                return foundation::unexpected(Status{StatusCode::InputOutputError});
            }
            if (e.type != GBX_NODE_DIRECTORY)
            {
                const std::string_view name{e.name, e.name_length};
                if (count == out.size())
                {
                    return count;
                }
                auto& item = out[count];
                if (item.filename.assign(name) && item.path.assign(dir) &&
                    item.path.append_char('/') && item.path.append(name))
                {
                    item.sizeBytes = static_cast<std::uint32_t>(e.size_bytes);
                    ++count;
                }
            }
            cookie = e.next_cookie;
        }
    }
    [[nodiscard]] Expected<std::size_t> ReadBinary(std::string_view path,
                                                   std::span<std::uint8_t> dst) noexcept override
    {
        return ReadFile(m_deps.storageClock, path, dst);
    }
    [[nodiscard]] Status WriteBinary(std::string_view path,
                                     std::span<const std::uint8_t> data) noexcept override
    {
        return WriteSaveFile(m_deps.storageClock, path, data);
    }
    std::span<std::uint8_t> AcquireWorkspace(std::size_t bytes) noexcept override
    {
        // A separate pinned TLSF lease exists only while a cartridge is mounted.
        constexpr std::size_t overhead = 4096U;
        if (!m_deps.pool || m_leased || bytes > 2097152U - overhead)
        {
            return {};
        }
        const auto lease = m_deps.pool->AllocateProcessArena(kOwner, bytes + overhead, 0ULL, true);
        if (!lease || !*lease)
        {
            return {};
        }
        m_leased = true;
        auto* ptr = static_cast<std::uint8_t*>((*lease)->Allocate(bytes, 16U));
        if (ptr)
        {
            return {ptr, bytes};
        }
        ReleaseWorkspace();
        return {};
    }
    void ReleaseWorkspace() noexcept override
    {
        if (m_leased)
        {
            (void)m_deps.pool->ReleaseProcessArena(kOwner, false);
            m_leased = false;
        }
    }

private:
    static constexpr GbxProcessId kOwner = 0x454D55U;
    ShellBridgeDeps& m_deps;
    bool m_leased{};
};

class VfsGameSavePort final : public apps::native_games::IArcadeSavePort,
                              public apps::roguelike::IDungeonSavePort
{
public:
    explicit VfsGameSavePort(TDeckStorageClock& sc) noexcept
        : m_sc(sc)
    {
    }
    [[nodiscard]] Status WriteSave(std::string_view path,
                                   std::span<const std::uint8_t> data) noexcept override
    {
        return WriteSaveFile(m_sc, path, data);
    }
    [[nodiscard]] Expected<std::size_t> ReadSave(std::string_view path,
                                                 std::span<std::uint8_t> dst) noexcept override
    {
        return ReadFile(m_sc, path, dst);
    }

private:
    TDeckStorageClock& m_sc;
};

class MixerEmulatorAudioSink final : public IEmulatorAudioSink
{
public:
    explicit MixerEmulatorAudioSink(ShellBridgeDeps& deps) noexcept
        : m_deps(deps)
    {
    }
    [[nodiscard]] Status SetEnabled(bool enabled) noexcept override
    {
        auto& out = m_deps.services.AudioOut();
        if (m_deps.radioAudio.IsPlaying())
        {
            m_enabled = false;
            return enabled ? Status{StatusCode::Busy} : Status::ok();
        }
        if (m_enabled == enabled)
        {
            return Status::ok();
        }
        if (enabled)
        {
            const auto st = out.configure_stream({16000U, 1U, 16U});
            if (!st)
            {
                return st;
            }
        }
        const auto st = out.set_amplifier_muted(!enabled, true);
        if (st)
        {
            m_enabled = enabled;
        }
        if (!enabled)
        {
            return out.configure_stream({});
        }
        return st;
    }
    [[nodiscard]] Status SubmitPcmSamples(std::span<const std::int16_t> samples,
                                          std::uint32_t rate) noexcept override
    {
        if (!m_enabled || rate != 16000U || m_deps.radioAudio.IsPlaying())
        {
            return StatusCode::InvalidState;
        }
        const auto n = m_deps.services.AudioOut().write_samples(samples);
        if (!n)
        {
            return n.error();
        }
        return *n == samples.size() ? Status::ok() : Status{StatusCode::WouldBlock};
    }

private:
    ShellBridgeDeps& m_deps;
    bool m_enabled{};
};
} // namespace games
} // namespace gbx::system_image
