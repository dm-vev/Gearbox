/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: Roguelike
 * File:   DungeonSavePersistence.hpp
 *
 * Persistent `/sd/saves/` best-run record and mid-run dungeon checkpoint
 * storage for `DungeonEngine`.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); zero dynamic allocation.
 *   - All persisted blobs are wrapped in CRC-32 verified `CheckpointEnvelope`.
 *   - Zero static mutable `.bss`/`.data`.
 *
 * Concurrency:
 *   - Single-threaded app-loop ownership.
 */

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Applications/Roguelike/DungeonEngine.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::roguelike
{

/// @brief Portable SD save-storage port for `/sd/saves/roguelike/roguelike_*`.
class IDungeonSavePort
{
public:
    virtual ~IDungeonSavePort() noexcept = default;

    [[nodiscard]] virtual foundation::Status
    WriteSave(std::string_view path, std::span<const std::uint8_t> data) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ReadSave(std::string_view path, std::span<std::uint8_t> outData) noexcept = 0;
};

/// @brief Best expedition run persisted to `/sd/saves/roguelike/roguelike_best.bin`.
struct DungeonBestRun
{
    std::uint16_t maxDepth{0U};
    std::uint16_t maxLevel{0U};
    std::uint32_t maxGold{0U};
};

/// @brief Saves/loads Roguelike best-run stats and mid-run checkpoints on `/sd/saves/`.
class DungeonSavePersistence
{
public:
    static constexpr std::uint32_t kBestMagic = 0x52474253U;
    static constexpr std::uint32_t kBestVersion = 1U;
    static constexpr std::string_view kBestPath = "/sd/saves/roguelike/roguelike_best.bin";
    static constexpr std::string_view kStatePath = "/sd/saves/roguelike/roguelike.state";

    [[nodiscard]] static foundation::Status SaveBestRun(const DungeonBestRun& best,
                                                        IDungeonSavePort& port) noexcept
    {
        std::array<std::uint8_t, 8U> payload{};
        foundation::BinaryWriter w{payload};
        if (!w.WriteU16(best.maxDepth).is_ok() || !w.WriteU16(best.maxLevel).is_ok() ||
            !w.WriteU32(best.maxGold).is_ok())
        {
            return w.GetStatus();
        }
        std::array<std::uint8_t, 32U> env{};
        const auto sealed =
            foundation::CheckpointEnvelope::Seal(kBestMagic, kBestVersion, payload, env);
        if (!sealed.has_value())
        {
            return sealed.error();
        }
        return port.WriteSave(kBestPath, {env.data(), std::min(sealed.value(), env.size())});
    }

    [[nodiscard]] static foundation::Expected<DungeonBestRun>
    LoadBestRun(IDungeonSavePort& port) noexcept
    {
        std::array<std::uint8_t, 32U> env{};
        const auto n = port.ReadSave(kBestPath, env);
        if (!n.has_value())
        {
            return foundation::unexpected(n.error());
        }
        const auto pl = foundation::CheckpointEnvelope::Verify(
            kBestMagic, kBestVersion, {env.data(), std::min(n.value(), env.size())});
        if (!pl.has_value())
        {
            return foundation::unexpected(pl.error());
        }
        foundation::BinaryReader r{pl.value()};
        const auto depth = r.ReadU16();
        const auto level = r.ReadU16();
        const auto gold = r.ReadU32();
        if (!depth || !level || !gold || !r.IsAtEnd())
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::CheckpointCorrupt});
        }
        return DungeonBestRun{*depth, *level, *gold};
    }

    [[nodiscard]] static foundation::Status SaveCheckpoint(const DungeonEngine& engine,
                                                           IDungeonSavePort& port,
                                                           std::span<std::uint8_t> scratch) noexcept
    {
        const auto n = engine.SaveCheckpoint(scratch);
        if (!n.has_value())
        {
            return n.error();
        }
        return port.WriteSave(kStatePath, scratch.subspan(0U, std::min(n.value(), scratch.size())));
    }

    [[nodiscard]] static foundation::Status LoadCheckpoint(DungeonEngine& engine,
                                                           IDungeonSavePort& port,
                                                           std::span<std::uint8_t> scratch) noexcept
    {
        const auto n = port.ReadSave(kStatePath, scratch);
        if (!n.has_value())
        {
            return n.error();
        }
        return engine.RestoreCheckpoint(scratch.subspan(0U, std::min(n.value(), scratch.size())));
    }
};

} // namespace gbx::apps::roguelike
