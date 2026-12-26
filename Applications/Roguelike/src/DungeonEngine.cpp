/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   DungeonEngine.cpp
 *
 * Implementation of turn stepping, procedural floor generation, combat,
 * ASCII rendering, and atomic checkpoint persistence for `DungeonEngine`.
 */

#include "gbx/Applications/Roguelike/DungeonEngine.hpp"

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::apps::roguelike
{
namespace
{
[[nodiscard]] std::int32_t AbsDiff(std::int32_t a, std::int32_t b) noexcept
{
    return (a >= b) ? (a - b) : (b - a);
}
[[nodiscard]] bool Overlap(const RoomRect& a, const RoomRect& b) noexcept
{
    return (a.x <= b.x + b.width) && (a.x + a.width >= b.x) && (a.y <= b.y + b.height) &&
           (a.y + a.height >= b.y);
}
template <typename T>
[[nodiscard]] std::span<const std::uint8_t> AsBytes(const T& v, std::size_t n) noexcept
{
    return {reinterpret_cast<const std::uint8_t*>(v.data()), n * sizeof(v[0U])};
}
template <typename T> [[nodiscard]] std::span<std::uint8_t> AsMutBytes(T& v, std::size_t n) noexcept
{
    return {reinterpret_cast<std::uint8_t*>(v.data()), n * sizeof(v[0U])};
}
} // namespace

bool DungeonEngine::StepTurn(MoveAction action) noexcept
{
    static constexpr std::array<std::int8_t, 5U> kDx{{0, 0, 0, -1, 1}};
    static constexpr std::array<std::int8_t, 5U> kDy{{0, -1, 1, 0, 0}};
    if (m_core.gameOver != 0U || static_cast<std::uint8_t>(action) > 4U)
    {
        return false;
    }
    const std::int32_t nx = m_core.playerX + kDx[static_cast<std::size_t>(action)];
    const std::int32_t ny = m_core.playerY + kDy[static_cast<std::size_t>(action)];
    const std::int32_t eIdx = (nx >= 0 && ny >= 0) ? FindEnemyAt(nx, ny) : -1;
    if (action != MoveAction::Wait && eIdx >= 0)
    {
        AttackEnemy(static_cast<std::size_t>(eIdx));
    }
    else if (TileAt(static_cast<std::uint8_t>(nx), static_cast<std::uint8_t>(ny)) == TileKind::Wall)
    {
        return false;
    }
    else
    {
        m_core.playerX = static_cast<std::uint8_t>(nx);
        m_core.playerY = static_cast<std::uint8_t>(ny);
        PickupLootAtPlayer();
    }
    ++m_core.turns;
    RunEnemyTurns();
    UpdateVisibility();
    return true;
}

void DungeonEngine::GenerateFloor() noexcept
{
    m_tiles.fill(static_cast<std::uint8_t>(TileKind::Wall));
    m_visibility.fill(0U);
    m_core.roomCount = m_core.enemyCount = m_core.itemCount = 0U;
    for (std::uint32_t tries = 0U; tries < 48U && m_core.roomCount < kMaxRooms; ++tries)
    {
        const auto w = static_cast<std::uint8_t>(4U + (NextRandom() % 5U));
        const auto h = static_cast<std::uint8_t>(4U + (NextRandom() % 4U));
        const RoomRect rm{static_cast<std::uint8_t>(1U + (NextRandom() % (kMapWidth - w - 2U))),
                          static_cast<std::uint8_t>(1U + (NextRandom() % (kMapHeight - h - 2U))), w,
                          h};
        bool hit = false;
        for (std::size_t i = 0U; i < m_core.roomCount; ++i)
        {
            hit = hit || Overlap(rm, m_rooms[i]);
        }
        if (!hit)
        {
            CarveRoom(rm);
            if (m_core.roomCount > 0U)
            {
                const RoomRect& p = m_rooms[m_core.roomCount - 1U];
                CarveCorridor(static_cast<std::uint8_t>(p.x + p.width / 2U),
                              static_cast<std::uint8_t>(p.y + p.height / 2U),
                              static_cast<std::uint8_t>(rm.x + rm.width / 2U),
                              static_cast<std::uint8_t>(rm.y + rm.height / 2U));
            }
            m_rooms[m_core.roomCount++] = rm;
        }
    }
    // Guarantee at least two connected rooms even if random placement collides repeatedly.
    if (m_core.roomCount < 2U)
    {
        m_rooms[0U] = {2U, 2U, 6U, 5U};
        m_rooms[1U] = {20U, 10U, 6U, 5U};
        CarveRoom(m_rooms[0U]);
        CarveRoom(m_rooms[1U]);
        CarveCorridor(5U, 4U, 23U, 12U);
        m_core.roomCount = 2U;
    }
    m_core.playerX = static_cast<std::uint8_t>(m_rooms[0U].x + m_rooms[0U].width / 2U);
    m_core.playerY = static_cast<std::uint8_t>(m_rooms[0U].y + m_rooms[0U].height / 2U);
    const RoomRect& last = m_rooms[m_core.roomCount - 1U];
    m_core.stairsX = static_cast<std::uint8_t>(last.x + last.width / 2U);
    m_core.stairsY = static_cast<std::uint8_t>(last.y + last.height / 2U);
    m_tiles[CellIndex(m_core.stairsX, m_core.stairsY)] =
        static_cast<std::uint8_t>(TileKind::StairsDown);
    PopulateEntities();
    UpdateVisibility();
}

void DungeonEngine::PopulateEntities() noexcept
{
    for (std::size_t i = 1U; i < m_core.roomCount; ++i)
    {
        const RoomRect& r = m_rooms[i];
        const auto ex = static_cast<std::uint8_t>(r.x + 1U);
        const auto ey = static_cast<std::uint8_t>(r.y + 1U);
        if (m_core.enemyCount < kMaxEnemies && !(ex == m_core.stairsX && ey == m_core.stairsY))
        {
            const std::uint32_t hp = 6U + static_cast<std::uint32_t>(m_core.depth) * 2U;
            const std::uint32_t atk = 1U + static_cast<std::uint32_t>(m_core.depth) / 2U;
            const std::uint32_t xp = 8U + static_cast<std::uint32_t>(m_core.depth) * 2U;
            m_enemies[m_core.enemyCount++] = {ex,
                                              ey,
                                              static_cast<std::int8_t>(hp > 127U ? 127U : hp),
                                              static_cast<std::int8_t>(atk > 127U ? 127U : atk),
                                              static_cast<std::uint8_t>(xp > 255U ? 255U : xp),
                                              1U};
        }
        if (m_core.itemCount < kMaxItems)
        {
            const ItemKind k = ((i % 2U) == 0U) ? ItemKind::Potion : ItemKind::Gold;
            const std::uint32_t rawGold = 10U * static_cast<std::uint32_t>(m_core.depth);
            const std::uint8_t val =
                (k == ItemKind::Potion)
                    ? std::uint8_t{8U}
                    : static_cast<std::uint8_t>(rawGold > 255U ? 255U : rawGold);
            m_items[m_core.itemCount++] = {static_cast<std::uint8_t>(r.x + r.width - 2U),
                                           static_cast<std::uint8_t>(r.y + r.height - 2U), k, val};
        }
    }
}

void DungeonEngine::PickupLootAtPlayer() noexcept
{
    for (std::size_t i = 0U; i < m_core.itemCount; ++i)
    {
        LootItem& it = m_items[i];
        if (it.kind != ItemKind::None && it.x == m_core.playerX && it.y == m_core.playerY)
        {
            const std::int32_t h = m_core.playerHp + it.value;
            m_core.gold += (it.kind == ItemKind::Gold) ? it.value : 0U;
            m_core.playerHp =
                (it.kind == ItemKind::Potion)
                    ? static_cast<std::int16_t>(h > m_core.playerMaxHp ? m_core.playerMaxHp : h)
                    : m_core.playerHp;
            PushLog((it.kind == ItemKind::Gold) ? "Picked up gold coins."
                                                : "Drank healing potion.");
            it.kind = ItemKind::None;
        }
    }
}

void DungeonEngine::AttackEnemy(std::size_t idx) noexcept
{
    EnemyState& e = m_enemies[idx];
    const std::int32_t nextHp = static_cast<std::int32_t>(e.hp) - m_core.playerAttack;
    e.hp = (nextHp <= 0) ? std::int8_t{0} : static_cast<std::int8_t>(nextHp);
    if (e.hp > 0)
    {
        PushLog("You strike the foe.");
        return;
    }
    e.alive = 0U;
    m_core.playerXp += e.xpReward;
    PushLog("Enemy defeated.");
    if (m_core.playerXp >= static_cast<std::uint32_t>(m_core.playerLevel) * 20U)
    {
        ++m_core.playerLevel;
        m_core.playerMaxHp = static_cast<std::int16_t>(m_core.playerMaxHp + 4);
        m_core.playerHp = m_core.playerMaxHp;
        ++m_core.playerAttack;
        PushLog("Level up!");
    }
}

void DungeonEngine::RunEnemyTurns() noexcept
{
    for (std::size_t i = 0U; i < m_core.enemyCount; ++i)
    {
        EnemyState& e = m_enemies[i];
        if (e.alive == 0U)
        {
            continue;
        }
        if (AbsDiff(e.x, m_core.playerX) + AbsDiff(e.y, m_core.playerY) == 1)
        {
            m_core.playerHp = static_cast<std::int16_t>(
                m_core.playerHp > e.attack ? m_core.playerHp - e.attack : 0);
            m_core.gameOver = (m_core.playerHp == 0) ? 1U : 0U;
            PushLog(m_core.gameOver != 0U ? "You fell in the crypt." : "Foe hits you.");
            if (m_core.gameOver != 0U)
            {
                return;
            }
            continue;
        }
        const bool horiz = AbsDiff(m_core.playerX, e.x) >= AbsDiff(m_core.playerY, e.y);
        const std::int32_t tx = e.x + (horiz ? (m_core.playerX > e.x ? 1 : -1) : 0);
        const std::int32_t ty = e.y + (!horiz ? (m_core.playerY > e.y ? 1 : -1) : 0);
        if (IsVisible(e.x, e.y) &&
            TileAt(static_cast<std::uint8_t>(tx), static_cast<std::uint8_t>(ty)) !=
                TileKind::Wall &&
            FindEnemyAt(tx, ty) < 0 && !(tx == m_core.playerX && ty == m_core.playerY))
        {
            e.x = static_cast<std::uint8_t>(tx);
            e.y = static_cast<std::uint8_t>(ty);
        }
    }
}

foundation::Status DungeonEngine::RenderAscii(std::span<char> output,
                                              std::uint16_t stride) const noexcept
{
    if (stride < kMapWidth || output.size() < static_cast<std::size_t>(stride) * kMapHeight)
    {
        return foundation::StatusCode::BufferTooSmall;
    }
    for (std::uint8_t y = 0U; y < kMapHeight; ++y)
    {
        for (std::uint8_t x = 0U; x < kMapWidth; ++x)
        {
            const TileKind t = TileAt(x, y);
            char g = IsExplored(x, y)
                         ? ((t == TileKind::Wall) ? '#' : (t == TileKind::StairsDown ? '>' : '.'))
                         : ' ';
            if (IsVisible(x, y))
            {
                for (std::size_t i = 0U; i < m_core.itemCount; ++i)
                {
                    if (m_items[i].kind != ItemKind::None && m_items[i].x == x && m_items[i].y == y)
                    {
                        g = (m_items[i].kind == ItemKind::Gold) ? '$' : '+';
                    }
                }
                g = (FindEnemyAt(x, y) >= 0) ? 'g' : g;
            }
            output[static_cast<std::size_t>(y) * stride + x] =
                (x == m_core.playerX && y == m_core.playerY) ? '@' : g;
        }
    }
    return foundation::Status::ok();
}

foundation::Expected<std::size_t>
DungeonEngine::SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    std::array<std::uint8_t, kMaxCheckpointPayloadBytes> payload{};
    foundation::BinaryWriter w{payload};
    bool ok =
        w.WriteBytes({reinterpret_cast<const std::uint8_t*>(&m_core), sizeof(m_core)}).is_ok() &&
        w.WriteBytes(m_tiles).is_ok() && w.WriteBytes(m_visibility).is_ok() &&
        w.WriteBytes(AsBytes(m_rooms, m_core.roomCount)).is_ok() &&
        w.WriteBytes(AsBytes(m_enemies, m_core.enemyCount)).is_ok() &&
        w.WriteBytes(AsBytes(m_items, m_core.itemCount)).is_ok();
    for (std::size_t i = 0U; ok && i < m_core.logCount; ++i)
    {
        ok = w.WriteLengthPrefixedString(m_log[i].view()).is_ok();
    }
    return ok ? foundation::CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion,
                                                     w.WrittenSpan(), destination)
              : foundation::unexpected(w.GetStatus());
}

foundation::Status DungeonEngine::RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept
{
    const auto pl = foundation::CheckpointEnvelope::Verify(kCheckpointMagic,
                                                           kCheckpointSchemaVersion, envelope);
    if (!pl.has_value())
    {
        return pl.error();
    }
    foundation::BinaryReader r{pl.value()};
    // Decode into a temporary engine so corrupt envelopes leave live state untouched.
    DungeonEngine t{};
    if (!r.ReadBytes({reinterpret_cast<std::uint8_t*>(&t.m_core), sizeof(t.m_core)}).is_ok() ||
        t.m_core.depth == 0U || t.m_core.playerLevel == 0U || t.m_core.playerX >= kMapWidth ||
        t.m_core.playerY >= kMapHeight || t.m_core.stairsX >= kMapWidth ||
        t.m_core.stairsY >= kMapHeight || t.m_core.roomCount > kMaxRooms ||
        t.m_core.enemyCount > kMaxEnemies || t.m_core.itemCount > kMaxItems ||
        t.m_core.logCount > kMaxLogEntries || !r.ReadBytes(t.m_tiles).is_ok() ||
        !r.ReadBytes(t.m_visibility).is_ok() ||
        !r.ReadBytes(AsMutBytes(t.m_rooms, t.m_core.roomCount)).is_ok() ||
        !r.ReadBytes(AsMutBytes(t.m_enemies, t.m_core.enemyCount)).is_ok() ||
        !r.ReadBytes(AsMutBytes(t.m_items, t.m_core.itemCount)).is_ok())
    {
        return foundation::StatusCode::CheckpointCorrupt;
    }
    for (std::size_t i = 0U; i < t.m_core.logCount; ++i)
    {
        const auto msg = r.ReadLengthPrefixedString();
        if (!msg.has_value() || msg.value().size() > kMaxLogLength)
        {
            return foundation::StatusCode::CheckpointCorrupt;
        }
        (void)t.m_log[i].assign(msg.value());
    }
    if (!r.IsAtEnd())
    {
        return foundation::StatusCode::CheckpointCorrupt;
    }
    *this = t;
    return foundation::Status::ok();
}

} // namespace gbx::apps::roguelike
