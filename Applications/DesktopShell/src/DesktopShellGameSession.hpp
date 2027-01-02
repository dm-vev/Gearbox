/*
 * Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
 * Layer: Layer 4 — World1 Applications | Module: GbxApplications (DesktopShell)
 * File: DesktopShellGameSession.hpp
 */
#pragma once

#include "gbx/Applications/DesktopShell/DesktopShell.hpp"
#include "gbx/Applications/NativeGames/ArcadeSavePersistence.hpp"
#include "gbx/Applications/Roguelike/DungeonSavePersistence.hpp"

namespace gbx::apps::desktop_shell::views
{
// The engine remains the first member for existing shell viewport clients.
struct ArcadeSession
{
    native_games::ArcadeGameEngine engine{};
    native_games::ArcadeHighScores scores{};
    std::array<std::uint8_t, native_games::ArcadeGameEngine::kMaxCheckpointPayloadBytes +
                                 foundation::CheckpointHeader::kEncodedBytes>
        scratch{};
    bool scoresDirty{}, changed{}, failed{};
    void Open(native_games::IArcadeSavePort* port, std::uint32_t seed) noexcept;
    void Start(native_games::ArcadeMode mode, std::uint32_t seed) noexcept;
    void Sync(native_games::IArcadeSavePort* port, bool checkpoint) noexcept;
};

struct DungeonSession
{
    roguelike::DungeonEngine engine{};
    roguelike::DungeonBestRun best{};
    std::array<std::uint8_t, roguelike::DungeonEngine::kMaxCheckpointPayloadBytes +
                                 foundation::CheckpointHeader::kEncodedBytes>
        scratch{};
    bool changed{}, failed{}, blink{};
    void Open(roguelike::IDungeonSavePort* port, std::uint32_t seed) noexcept;
    void Sync(roguelike::IDungeonSavePort* port) noexcept;
};

static_assert(std::is_standard_layout_v<ArcadeSession> &&
              std::is_standard_layout_v<DungeonSession>);
void HandleGameInput(DesktopShell& shell, const ShellInputEvent& ev) noexcept;
void HandleRoguelikeInput(DesktopShell& shell, const ShellInputEvent& ev) noexcept;
void FlushGameSession(DesktopShell& shell) noexcept;
void TickGameSession(DesktopShell& shell, std::uint32_t dt, std::uint64_t nowMs) noexcept;
} // namespace gbx::apps::desktop_shell::views
