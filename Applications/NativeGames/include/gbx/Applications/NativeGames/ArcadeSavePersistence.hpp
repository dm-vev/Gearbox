/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: NativeGames
 * File:   ArcadeSavePersistence.hpp
 *
 * Persistent `/sd/saves/` high-score table and mid-game checkpoint storage for
 * `ArcadeGameEngine` (Snake and Breakout).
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

#include "gbx/Applications/NativeGames/ArcadeGameEngine.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::native_games
{

/// @brief Portable SD save-storage port for `/sd/saves/games/arcade_*`.
class IArcadeSavePort
{
public:
    virtual ~IArcadeSavePort() noexcept = default;

    [[nodiscard]] virtual foundation::Status
    WriteSave(std::string_view path, std::span<const std::uint8_t> data) noexcept = 0;

    [[nodiscard]] virtual foundation::Expected<std::size_t>
    ReadSave(std::string_view path, std::span<std::uint8_t> outData) noexcept = 0;
};

/// @brief High-score record persisted across Snake and Breakout sessions.
struct ArcadeHighScores
{
    std::uint32_t snakeBest{0U};
    std::uint32_t breakoutBest{0U};
};

/// @brief Saves/loads arcade high-scores and mid-game checkpoints on `/sd/saves/`.
class ArcadeSavePersistence
{
public:
    static constexpr std::uint32_t kScoresMagic = 0x41524353U;
    static constexpr std::uint32_t kScoresVersion = 1U;
    static constexpr std::string_view kScoresPath = "/sd/saves/games/arcade_scores.bin";
    static constexpr std::string_view kStatePath = "/sd/saves/games/arcade.state";

    [[nodiscard]] static foundation::Status SaveScores(const ArcadeHighScores& scores,
                                                       IArcadeSavePort& port) noexcept
    {
        std::array<std::uint8_t, 8U> payload{};
        foundation::BinaryWriter w{payload};
        if (!w.WriteU32(scores.snakeBest).is_ok() || !w.WriteU32(scores.breakoutBest).is_ok())
        {
            return w.GetStatus();
        }
        std::array<std::uint8_t, 32U> env{};
        const auto sealed =
            foundation::CheckpointEnvelope::Seal(kScoresMagic, kScoresVersion, payload, env);
        if (!sealed.has_value())
        {
            return sealed.error();
        }
        return port.WriteSave(kScoresPath, {env.data(), std::min(sealed.value(), env.size())});
    }

    [[nodiscard]] static foundation::Expected<ArcadeHighScores>
    LoadScores(IArcadeSavePort& port) noexcept
    {
        std::array<std::uint8_t, 32U> env{};
        const auto n = port.ReadSave(kScoresPath, env);
        if (!n.has_value())
        {
            return foundation::unexpected(n.error());
        }
        const auto pl = foundation::CheckpointEnvelope::Verify(
            kScoresMagic, kScoresVersion, {env.data(), std::min(n.value(), env.size())});
        if (!pl.has_value())
        {
            return foundation::unexpected(pl.error());
        }
        foundation::BinaryReader r{pl.value()};
        const auto snake = r.ReadU32();
        const auto breakout = r.ReadU32();
        if (!snake || !breakout || !r.IsAtEnd())
        {
            return foundation::unexpected(
                foundation::Status{foundation::StatusCode::CheckpointCorrupt});
        }
        return ArcadeHighScores{*snake, *breakout};
    }

    [[nodiscard]] static foundation::Status SaveCheckpoint(const ArcadeGameEngine& engine,
                                                           IArcadeSavePort& port,
                                                           std::span<std::uint8_t> scratch) noexcept
    {
        const auto n = engine.SaveCheckpoint(scratch);
        if (!n.has_value())
        {
            return n.error();
        }
        return port.WriteSave(kStatePath, scratch.subspan(0U, std::min(n.value(), scratch.size())));
    }

    [[nodiscard]] static foundation::Status LoadCheckpoint(ArcadeGameEngine& engine,
                                                           IArcadeSavePort& port,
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

} // namespace gbx::apps::native_games
