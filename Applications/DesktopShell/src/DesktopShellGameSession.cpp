/*
 * Gearbox6 OS — Copyright (c) 2026 Gearbox6 Project
 * Layer: Layer 4 — World1 Applications | Module: GbxApplications (DesktopShell)
 * File: DesktopShellGameSession.cpp
 */
#include "DesktopShellGameSession.hpp"
#include "gbx/Applications/DesktopShell/DesktopShellLiveContext.hpp"
#include <algorithm>

namespace gbx::apps::desktop_shell::views
{
using native_games::ArcadeMode;
using native_games::ArcadeSavePersistence;
using roguelike::DungeonSavePersistence;

namespace
{
bool LoadFailed(foundation::Status status) noexcept
{
    return !status.is_ok() && status.code() != foundation::StatusCode::NotFound;
}
} // namespace

void ArcadeSession::Start(ArcadeMode mode, std::uint32_t seed) noexcept
{
    engine.Reset(mode, seed, true);
    engine.SetHighScore(mode == ArcadeMode::Snake ? scores.snakeBest : scores.breakoutBest);
    engine.Start();
    changed = true;
}

void ArcadeSession::Open(native_games::IArcadeSavePort* port, std::uint32_t seed) noexcept
{
    if (port)
    {
        const auto saved = ArcadeSavePersistence::LoadScores(*port);
        if (saved)
        {
            scores = *saved;
        }
        else
        {
            failed = LoadFailed(saved.error());
        }
        const auto restored = ArcadeSavePersistence::LoadCheckpoint(engine, *port, scratch);
        if (restored.is_ok())
        {
            auto& best =
                engine.Mode() == ArcadeMode::Snake ? scores.snakeBest : scores.breakoutBest;
            engine.SetHighScore(std::max(engine.HighScore(), best));
            return;
        }
        failed |= LoadFailed(restored);
    }
    Start(ArcadeMode::Snake, seed);
    changed = false;
}

void ArcadeSession::Sync(native_games::IArcadeSavePort* port, bool checkpoint) noexcept
{
    auto& best = engine.Mode() == ArcadeMode::Snake ? scores.snakeBest : scores.breakoutBest;
    if (engine.HighScore() > best)
    {
        best = engine.HighScore();
        scoresDirty = true;
    }
    if (!port || (!scoresDirty && !(checkpoint && changed)))
    {
        return;
    }
    if (scoresDirty)
    {
        scoresDirty = !ArcadeSavePersistence::SaveScores(scores, *port).is_ok();
    }
    if (checkpoint && changed)
    {
        changed = !ArcadeSavePersistence::SaveCheckpoint(engine, *port, scratch).is_ok();
    }
    failed = scoresDirty || (checkpoint && changed);
}

void DungeonSession::Open(roguelike::IDungeonSavePort* port, std::uint32_t seed) noexcept
{
    if (port)
    {
        const auto saved = DungeonSavePersistence::LoadBestRun(*port);
        if (saved)
        {
            best = *saved;
        }
        else
        {
            failed = LoadFailed(saved.error());
        }
        const auto restored = DungeonSavePersistence::LoadCheckpoint(engine, *port, scratch);
        if (restored.is_ok())
        {
            return;
        }
        failed |= LoadFailed(restored);
    }
    engine.NewGame(seed);
}

void DungeonSession::Sync(roguelike::IDungeonSavePort* port) noexcept
{
    if (!changed || !port)
    {
        return;
    }
    const bool improved = engine.Depth() > best.maxDepth || engine.PlayerLevel() > best.maxLevel ||
                          engine.Gold() > best.maxGold;
    if (improved)
    {
        const roguelike::DungeonBestRun next{std::max(best.maxDepth, engine.Depth()),
                                             std::max(best.maxLevel, engine.PlayerLevel()),
                                             std::max(best.maxGold, engine.Gold())};
        failed = !DungeonSavePersistence::SaveBestRun(next, *port).is_ok();
        if (!failed)
        {
            best = next;
        }
    }
    else
    {
        failed = false;
    }
    failed |= !DungeonSavePersistence::SaveCheckpoint(engine, *port, scratch).is_ok();
    changed = failed;
}

void FlushGameSession(DesktopShell& shell) noexcept
{
    auto* ctx = shell.LiveContext();
    if (!ctx)
    {
        return;
    }
    if (shell.CurrentApp() == ActiveAppId::NativeGames)
    {
        if (auto* game = shell.ActiveStateAs<ArcadeSession>())
        {
            game->Sync(ctx->arcadePort, true);
        }
    }
    else if (shell.CurrentApp() == ActiveAppId::Roguelike)
    {
        if (auto* dungeon = shell.ActiveStateAs<DungeonSession>())
        {
            dungeon->Sync(ctx->dungeonPort);
        }
    }
}

void TickGameSession(DesktopShell& shell, std::uint32_t dt, std::uint64_t nowMs) noexcept
{
    if (shell.CurrentApp() == ActiveAppId::Roguelike)
    {
        if (auto* dungeon = shell.ActiveStateAs<DungeonSession>())
        {
            dungeon->blink = (nowMs / 400U) % 2U != 0U;
        }
        return;
    }
    auto* game = shell.ActiveStateAs<ArcadeSession>();
    if (game && game->engine.AdvanceMs(dt))
    {
        game->changed = true;
        const auto* ctx = shell.LiveContext();
        game->Sync(ctx ? ctx->arcadePort : nullptr,
                   game->engine.State() != native_games::PlayState::Running);
    }
}
using K = ShellKey;
using sz = std::size_t;
using native_games::Direction;
using roguelike::MoveAction;
void HandleGameInput(DesktopShell& shell, const ShellInputEvent& ev) noexcept
{
    auto* session = shell.ActiveStateAs<ArcadeSession>();
    if (!session)
    {
        return;
    }
    auto* g = &session->engine;
    session->changed = true;
    const K k = ev.key;
    if (k == K::Menu || (k == K::Char && (ev.ascii | 32) == 'p'))
    {
        g->TogglePause();
        return FlushGameSession(shell);
    }
    if (k == K::Tab || k == K::Enter)
    {
        const auto alt = g->Mode() == ArcadeMode::Snake ? ArcadeMode::Breakout : ArcadeMode::Snake;
        session->Start(k == K::Tab ? alt : g->Mode(),
                       shell.LiveContext() ? static_cast<std::uint32_t>(shell.LastTickMs())
                                           : 0x13579BDFU);
        return FlushGameSession(shell);
    }
    const bool sn = g->Mode() == ArcadeMode::Snake;
    const bool lr = (k == K::Left || k == K::Right);
    lr ? (sn ? g->SetDirection(k == K::Left ? Direction::Left : Direction::Right)
             : g->MovePaddle(k == K::Left ? -2 : 2))
       : ((sn && (k == K::Up || k == K::Down))
              ? g->SetDirection(k == K::Up ? Direction::Up : Direction::Down)
              : void());
}
void HandleRoguelikeInput(DesktopShell& shell, const ShellInputEvent& ev) noexcept
{
    auto* session = shell.ActiveStateAs<DungeonSession>();
    auto* d = session ? &session->engine : nullptr;
    constexpr MoveAction kMv[4]{MoveAction::North, MoveAction::South, MoveAction::West,
                                MoveAction::East};
    if (!d)
    {
        return;
    }
    const K k = ev.key;
    if (k == K::Enter || k == K::Menu)
    {
        (!d->IsGameOver() && d->PlayerX() == d->StairsX() && d->PlayerY() == d->StairsY())
            ? (void)d->DescendStairs()
            : d->NewGame((shell.LiveContext() ? static_cast<std::uint32_t>(shell.LastTickMs())
                                              : 0x2468ACE1U) +
                         d->Turns());
        session->changed = true;
    }
    else if (k >= K::Up && k <= K::Right)
    {
        session->changed |= d->StepTurn(kMv[sz(k) - sz(K::Up)]);
    }
    FlushGameSession(shell);
}
} // namespace gbx::apps::desktop_shell::views
