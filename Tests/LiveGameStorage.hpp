/*
 * Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
 * Layer: Tests — Host ASan/UBSan Verification | Module: GbxTests
 * File: LiveGameStorage.hpp
 */
#pragma once
#include "gbx/Applications/Emulators/EmulatorLiveRuntime.hpp"
#include "gbx/Applications/NativeGames/ArcadeSavePersistence.hpp"
#include "gbx/Applications/Roguelike/DungeonSavePersistence.hpp"
#include <algorithm>
#include <array>
#include <cstring>

namespace live_games
{
using namespace gbx::apps;
using namespace gbx::apps::emulators;
using namespace gbx::foundation;
using Bytes = std::span<std::uint8_t>;
using Data = std::span<const std::uint8_t>;
using Path = std::string_view;

struct File
{
    StaticString<96> path{};
    std::array<std::uint8_t, 70000> data{};
    std::size_t length{};
};

struct Storage final : IEmulatorStoragePort,
                       IEmulatorAudioSink,
                       native_games::IArcadeSavePort,
                       roguelike::IDungeonSavePort
{
    std::array<File, 12> files{};
    std::array<std::uint8_t, 512U * 1024U> workspace{};
    std::array<std::uint8_t, 128U * 1024U> image{};
    unsigned scans{}, samples{}, writes{};
    bool enabled{}, empty{}, busy{}, failWrite{}, shortRead{}, noMemory{}, paged{};

    [[nodiscard]] std::span<std::uint8_t> AcquireWorkspace(std::size_t n) noexcept override
    {
        if (busy || noMemory || n > workspace.size())
        {
            return {};
        }
        busy = true;
        return std::span{workspace}.first(n);
    }
    void ReleaseWorkspace() noexcept override
    {
        busy = false;
        workspace.fill(0xDBU);
    }
    [[nodiscard]] Status SetEnabled(bool on) noexcept override
    {
        enabled = on;
        return Status::ok();
    }
    [[nodiscard]] Status SubmitPcmSamples(std::span<const std::int16_t> pcm,
                                          std::uint32_t hz) noexcept override
    {
        if (!enabled || hz != 16000U)
        {
            return StatusCode::InvalidState;
        }
        for (auto v : pcm)
        {
            if (v)
            {
                ++samples;
            }
        }
        return Status::ok();
    }
    [[nodiscard]] Expected<std::size_t> ListPage(Path dir, std::span<RomCatalogEntry> out,
                                                 std::uint64_t& cookie) noexcept override
    {
        if (paged && dir == "/sd/roms/gb")
        {
            if (cookie == 0)
            {
                for (auto& file : out)
                {
                    (void)file.filename.assign("Paged.gb");
                    file.sizeBytes = image.size();
                }
                cookie = 81;
                return out.size();
            }
            if (cookie != 81)
            {
                return unexpected(Status{StatusCode::InvalidState});
            }
        }
        cookie = 0;
        return ListRoms(dir, out);
    }
    [[nodiscard]] Expected<std::size_t> ListRoms(Path dir,
                                                 std::span<RomCatalogEntry> out) noexcept override
    {
        ++scans;
        std::size_t n = 0;
        auto add = [&](Path name, std::uint32_t size)
        {
            if (n >= out.size())
            {
                return;
            }
            (void)out[n].filename.assign(name);
            out[n++].sizeBytes = size;
        };
        if (empty)
        {
            return 0U;
        }
        if (dir == "/sd/roms/gb")
        {
            add("Cave.Gb", image.size());
            add("notes.txt", 12);
        }
        if (dir == "/sd/roms/gbc")
        {
            add("Color.gbc", 32768);
        }
        if (dir == "/sd/roms/nes")
        {
            add("Blocks.NES", 16 + 65536 + 8192);
        }
        if (dir == "/sd/roms/chip8")
        {
            add("Beep.ch8", 6);
            add("Big.ch8", 4096);
        }
        if (dir == "/sd/roms/if")
        {
            add("Hall.Z3", 98304);
            add("Story.Z5", 80000);
        }
        if (dir == "/sd/roms")
        {
            add("Loose.ch8", 6);
        }
        return n;
    }
    [[nodiscard]] File* Find(Path path) noexcept
    {
        for (auto& f : files)
        {
            if (f.path.view() == path)
            {
                return &f;
            }
        }
        return nullptr;
    }
    [[nodiscard]] Expected<std::size_t> ReadSave(Path path, Bytes out) noexcept override
    {
        const auto* file = Find(path);
        if (!file)
        {
            return unexpected(Status{StatusCode::NotFound});
        }
        const auto n = std::min(out.size(), file->length);
        std::copy_n(file->data.begin(), n, out.begin());
        return n;
    }
    [[nodiscard]] Status WriteSave(Path path, Data bytes) noexcept override
    {
        if (failWrite || !path.starts_with("/sd/saves/"))
        {
            return StatusCode::InputOutputError;
        }
        auto* file = Find(path);
        if (!file)
        {
            file = Find("");
        }
        if (!file || bytes.size() > file->data.size() || !file->path.assign(path))
        {
            return StatusCode::OutOfMemory;
        }
        ++writes;
        std::copy(bytes.begin(), bytes.end(), file->data.begin());
        file->length = bytes.size();
        return Status::ok();
    }
    [[nodiscard]] Status WriteBinary(Path path, Data data) noexcept override
    {
        return WriteSave(path, data);
    }
    [[nodiscard]] Expected<std::size_t> ReadBinary(Path path, Bytes out) noexcept override
    {
        if (!path.starts_with("/sd/roms/"))
        {
            return ReadSave(path, out);
        }
        image.fill(0);
        if (path == "/sd/roms/gb/Cave.Gb" || path == "/sd/roms/gbc/Color.gbc")
        {
            image[0x147] = 3;
            image[0x149] = 3;
            image[65536] = 0x42;
            image[0x100] = 0x76;
        }
        else if (path == "/sd/roms/nes/Blocks.NES")
        {
            std::memcpy(image.data(), "NES\x1A", 4);
            image[4] = 4;
            image[5] = 1;
            image[6] = 0x22;
            image[16 + 32768] = 0x98;
            image[16 + 65532] = 0x00;
            image[16 + 65533] = 0x80;
        }
        else if (path == "/sd/roms/chip8/Beep.ch8" || path == "/sd/roms/Loose.ch8")
        {
            constexpr std::array<std::uint8_t, 6> beep{0x60, 8, 0xF0, 0x18, 0x12, 0};
            std::copy(beep.begin(), beep.end(), image.begin());
            out = out.first(beep.size());
        }
        else if (path == "/sd/roms/if/Hall.Z3" || path == "/sd/roms/if/Story.Z5")
        {
            image[0] = path.ends_with("Z3") ? 3 : 5;
            image[7] = 64;
            image[14] = 0x50;
            image[64] = 0xBA;
        }
        else
        {
            return unexpected(Status{StatusCode::NotFound});
        }
        if (out.size() > image.size())
        {
            return unexpected(Status{StatusCode::OutOfRange});
        }
        std::copy_n(image.begin(), out.size(), out.begin());
        return out.size() - (shortRead ? 1U : 0U);
    }
};
} // namespace live_games
