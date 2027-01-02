/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests (Host ASan + UBSan)
 * Module: Stage4LiveTestHarness
 * File:   Stage4LiveTestHarness.hpp
 *
 * Shared zero-heap in-memory VFS and port stubs for `TestStage4AppsLiveWiring`.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

#include "gbx/Applications/AiAssistant/AiLiveBinding.hpp"
#include "gbx/Applications/BookReader/BookLibraryVfs.hpp"
#include "gbx/Applications/Emulators/EmulatorLiveRuntime.hpp"
#include "gbx/Applications/FileManager/FileBrowserLiveVfs.hpp"
#include "gbx/Applications/Launcher/LauncherLiveBinding.hpp"
#include "gbx/Applications/MailClient/MailLiveBinding.hpp"
#include "gbx/Applications/MediaPlayer/MediaLiveAudioBinding.hpp"
#include "gbx/Applications/MeshCommunicator/MeshLiveBinding.hpp"
#include "gbx/Applications/NativeGames/ArcadeSavePersistence.hpp"
#include "gbx/Applications/OfflineMaps/MapLiveOverlay.hpp"
#include "gbx/Applications/PocketPim/PimStorageSync.hpp"
#include "gbx/Applications/Profiles/ProfileLiveBinding.hpp"
#include "gbx/Applications/Roguelike/DungeonSavePersistence.hpp"
#include "gbx/Applications/RssReader/RssLiveBinding.hpp"
#include "gbx/Applications/Shell/ShellLiveBindings.hpp"
#include "gbx/Applications/TelegramCommunicator/TelegramLiveBinding.hpp"
#include "gbx/Applications/Terminal/TerminalLiveSession.hpp"
#include "gbx/Foundation/PathView.hpp"
#include "gbx/Foundation/StaticString.hpp"

namespace gbx::test::stage4
{

using namespace gbx::foundation;

struct MemFile
{
    StaticString<96U> path{};
    std::array<std::uint8_t, 512U> data{};
    std::size_t size{0U};
    bool isDir{false};
    bool used{false};
};

struct MemFs
{
    std::array<MemFile, 16U> files{};

    MemFile* Find(std::string_view p) noexcept
    {
        for (auto& f : files)
        {
            if (f.used && f.path.view() == p)
            {
                return &f;
            }
        }
        return nullptr;
    }

    [[nodiscard]] Status Put(std::string_view p, std::span<const std::uint8_t> d,
                             bool dir = false) noexcept
    {
        MemFile* f = Find(p);
        for (auto& s : files)
        {
            if (f == nullptr && !s.used)
            {
                f = &s;
            }
        }
        if (f == nullptr || d.size() > f->data.size())
        {
            return StatusCode::NoSpaceLeft;
        }
        f->used = true;
        f->isDir = dir;
        (void)f->path.assign(p);
        f->size = d.size();
        if (!d.empty())
        {
            std::memcpy(f->data.data(), d.data(), d.size());
        }
        return Status::ok();
    }

    [[nodiscard]] Expected<std::size_t> Get(std::string_view p,
                                            std::span<std::uint8_t> out) const noexcept
    {
        for (const auto& f : files)
        {
            if (f.used && !f.isDir && f.path.view() == p)
            {
                const std::size_t n = (f.size < out.size()) ? f.size : out.size();
                if (n > 0U)
                {
                    std::memcpy(out.data(), f.data.data(), n);
                }
                return n;
            }
        }
        return unexpected(Status{StatusCode::NotFound});
    }
};

struct FakeFmPort final : gbx::apps::file_manager::IFileSystemPort
{
    MemFs& fs;
    bool failListing{};
    explicit FakeFmPort(MemFs& m) noexcept
        : fs(m)
    {
    }

    [[nodiscard]] Expected<std::size_t>
    ListDirectory(std::string_view dir,
                  std::span<gbx::apps::file_manager::VfsRawEntry> out) noexcept override
    {
        if (failListing)
            return Status{StatusCode::InputOutputError};
        std::size_t n = 0U;
        for (const auto& f : fs.files)
        {
            if (f.used && f.path.view() != "/" &&
                PathView{f.path.view()}.parent_path().view() == dir && n < out.size())
            {
                (void)out[n].name.assign(PathView{f.path.view()}.file_name());
                out[n].kind = f.isDir ? gbx::apps::file_manager::FileKind::Directory
                                      : gbx::apps::file_manager::FileKind::RegularFile;
                out[n++].sizeBytes = static_cast<std::uint32_t>(f.size);
            }
        }
        return n;
    }

    [[nodiscard]] Expected<gbx::apps::file_manager::VfsRawEntry>
    Stat(std::string_view p) noexcept override
    {
        auto* f = fs.Find(p);
        if (f == nullptr)
        {
            return unexpected(Status{StatusCode::NotFound});
        }
        gbx::apps::file_manager::VfsRawEntry e{};
        (void)e.name.assign(PathView{p}.file_name());
        e.kind = f->isDir ? gbx::apps::file_manager::FileKind::Directory
                          : gbx::apps::file_manager::FileKind::RegularFile;
        e.sizeBytes = static_cast<std::uint32_t>(f->size);
        return e;
    }

    [[nodiscard]] Status CreateDirectory(std::string_view p) noexcept override
    {
        return fs.Put(p, {}, true);
    }

    [[nodiscard]] Status Remove(std::string_view p) noexcept override
    {
        auto* f = fs.Find(p);
        return (f != nullptr) ? (f->used = false, Status::ok()) : StatusCode::NotFound;
    }

    [[nodiscard]] Status Rename(std::string_view s, std::string_view d) noexcept override
    {
        auto* f = fs.Find(s);
        return (f != nullptr) ? ((void)f->path.assign(d), Status::ok()) : StatusCode::NotFound;
    }

    [[nodiscard]] Status CopyFile(std::string_view s, std::string_view d,
                                  std::span<std::uint8_t>) noexcept override
    {
        auto* f = fs.Find(s);
        return (f != nullptr) ? fs.Put(d, {f->data.data(), f->size}, false) : StatusCode::NotFound;
    }

    [[nodiscard]] Expected<std::size_t> ReadFile(std::string_view p,
                                                 std::span<std::uint8_t> out) noexcept override
    {
        return fs.Get(p, out);
    }

    [[nodiscard]] Status WriteFile(std::string_view p,
                                   std::span<const std::uint8_t> d) noexcept override
    {
        return fs.Put(p, d, false);
    }
};

struct AllServicePorts final : gbx::apps::mesh_communicator::IMeshLivePort,
                               gbx::apps::telegram_communicator::ITelegramLivePort,
                               gbx::apps::mail_client::IMailLivePort,
                               gbx::apps::rss_reader::IRssLivePort,
                               gbx::apps::ai_assistant::IAiLivePort,
                               gbx::apps::profiles::IProfilePolicyTarget,
                               gbx::apps::launcher::ILauncherLivePort,
                               gbx::apps::native_games::IArcadeSavePort,
                               gbx::apps::roguelike::IDungeonSavePort
{
    MemFs fs{};
    bool failTx{false};
    bool rejectQueue{};
    std::uint8_t lastBl{0U};
    std::uint32_t lastMailId{0U};
    std::array<StaticString<32U>, 2U> queuedMailSubjects{};
    std::size_t queuedMailCount{0U};

    [[nodiscard]] Status TransmitWire(gbx::api::mesh_radio::MeshProtocolKind,
                                      std::span<const std::uint8_t>) noexcept override
    {
        return failTx ? StatusCode::TimedOut : Status::ok();
    }
    [[nodiscard]] Status
    NotifyProtocolSwitch(gbx::api::mesh_radio::MeshProtocolKind) noexcept override
    {
        return Status::ok();
    }
    [[nodiscard]] Status QueueOutbox(gbx::api::mesh_radio::MeshProtocolKind,
                                     std::span<const std::uint8_t>) noexcept override
    {
        return rejectQueue ? Status{StatusCode::QueueFull} : Status::ok();
    }
    [[nodiscard]] Status EnqueueOutboxMessage(std::int64_t, std::int64_t,
                                              std::string_view) noexcept override
    {
        return rejectQueue ? Status{StatusCode::QueueFull} : Status::ok();
    }
    [[nodiscard]] bool HasMediaCache(std::uint64_t) const noexcept override { return true; }
    [[nodiscard]] Status
    EnqueueOutbox(const gbx::apps::mail_client::QueuedMail& m) noexcept override
    {
        if (rejectQueue)
            return StatusCode::QueueFull;
        lastMailId = m.queueId;
        if (queuedMailCount < queuedMailSubjects.size())
        {
            (void)queuedMailSubjects[queuedMailCount++].assign(m.subject.view());
        }
        return Status::ok();
    }
    [[nodiscard]] Status RequestFeedRefresh(std::uint32_t) noexcept override
    {
        return Status::ok();
    }
    [[nodiscard]] Status DispatchPrompt(std::uint32_t, gbx::apps::ai_assistant::AiModelPreset,
                                        std::string_view) noexcept override
    {
        return rejectQueue ? Status{StatusCode::QueueFull} : Status::ok();
    }
    [[nodiscard]] Status QueueOfflinePrompt(std::uint32_t, std::string_view) noexcept override
    {
        return rejectQueue ? Status{StatusCode::QueueFull} : Status::ok();
    }
    [[nodiscard]] Status ApplyPolicy(const gbx::apps::profiles::ProfilePolicy& p) noexcept override
    {
        return (lastBl = p.backlightPercent, Status::ok());
    }
    [[nodiscard]] Expected<std::size_t>
    ScanInstalledPackages(std::span<gbx::apps::launcher::InstalledAppInfo> o) noexcept override
    {
        (void)o[0].appId.assign("gbx.mesh");
        o[0].unreadCount = 3U;
        return 1U;
    }
    [[nodiscard]] Status WriteCache(std::string_view p,
                                    std::span<const std::uint8_t> d) noexcept override
    {
        return fs.Put(p, d);
    }
    [[nodiscard]] Expected<std::size_t> ReadCache(std::string_view p,
                                                  std::span<std::uint8_t> o) noexcept override
    {
        return fs.Get(p, o);
    }
    [[nodiscard]] Status WriteState(std::string_view p,
                                    std::span<const std::uint8_t> d) noexcept override
    {
        return fs.Put(p, d);
    }
    [[nodiscard]] Expected<std::size_t> ReadState(std::string_view p,
                                                  std::span<std::uint8_t> o) noexcept override
    {
        return fs.Get(p, o);
    }
    [[nodiscard]] Status WriteSave(std::string_view p,
                                   std::span<const std::uint8_t> d) noexcept override
    {
        return fs.Put(p, d);
    }
    [[nodiscard]] Expected<std::size_t> ReadSave(std::string_view p,
                                                 std::span<std::uint8_t> o) noexcept override
    {
        return fs.Get(p, o);
    }
};

} // namespace gbx::test::stage4
