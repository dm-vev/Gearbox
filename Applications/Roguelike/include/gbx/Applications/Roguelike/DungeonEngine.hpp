/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   DungeonEngine.hpp
 *
 * Deterministic turn-based ASCII dungeon crawler with symmetric visibility,
 * procedural room/corridor carving, enemy turns, leveling, bounded log, and
 * sealed CRC-32 checkpoint persistence.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/StaticString.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::apps::roguelike
{

/// Terrain cell type stored in the floor tile grid.
enum class TileKind : std::uint8_t
{
    Wall = 0U,
    Floor = 1U,
    StairsDown = 2U,
};
/// Pickup item classification on a floor tile.
enum class ItemKind : std::uint8_t
{
    None = 0U,
    Gold = 1U,
    Potion = 2U,
};
/// Player action submitted to `DungeonEngine::StepTurn()`.
enum class MoveAction : std::uint8_t
{
    Wait = 0U,
    North = 1U,
    South = 2U,
    West = 3U,
    East = 4U,
};

/// Axis-aligned rectangular room carved on the map grid.
struct RoomRect
{
    std::uint8_t x{0U};
    std::uint8_t y{0U};
    std::uint8_t width{0U};
    std::uint8_t height{0U};
};
/// Runtime state for a single dungeon enemy instance.
struct EnemyState
{
    std::uint8_t x{0U};
    std::uint8_t y{0U};
    std::int8_t hp{0};
    std::int8_t attack{1};
    std::uint8_t xpReward{5U};
    std::uint8_t alive{0U};
};
/// Floor loot pickup placed in carved rooms.
struct LootItem
{
    std::uint8_t x{0U};
    std::uint8_t y{0U};
    ItemKind kind{ItemKind::None};
    std::uint8_t value{0U};
};
/// Fixed-layout POD core snapshot serialized verbatim into checkpoints.
struct DungeonCoreState
{
    std::uint32_t rngState{1U};
    std::uint32_t seed{1U};
    std::uint32_t turns{0U};
    std::uint32_t playerXp{0U};
    std::uint32_t gold{0U};
    std::uint16_t depth{1U};
    std::uint16_t playerLevel{1U};
    std::int16_t playerHp{24};
    std::int16_t playerMaxHp{24};
    std::int8_t playerAttack{6};
    std::uint8_t playerX{1U};
    std::uint8_t playerY{1U};
    std::uint8_t stairsX{1U};
    std::uint8_t stairsY{1U};
    std::uint8_t roomCount{0U};
    std::uint8_t enemyCount{0U};
    std::uint8_t itemCount{0U};
    std::uint8_t logCount{0U};
    std::uint8_t gameOver{0U};
    std::uint8_t reserved{0U};
};
static_assert(sizeof(DungeonCoreState) == 40U);

/// Deterministic turn-based ASCII dungeon crawler with symmetric visibility,
/// room carving, enemy turns, progression, compact log, and CRC-32 checkpointing.
class DungeonEngine
{
public:
    static constexpr std::uint32_t kCheckpointMagic = 0x524F4755U; // "ROGU"
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;
    static constexpr std::uint8_t kMapWidth = 32U;
    static constexpr std::uint8_t kMapHeight = 20U;
    static constexpr std::size_t kMapCells = static_cast<std::size_t>(kMapWidth) * kMapHeight;
    static constexpr std::size_t kMaxRooms = 8U;
    static constexpr std::size_t kMaxEnemies = 12U;
    static constexpr std::size_t kMaxItems = 12U;
    static constexpr std::size_t kMaxLogEntries = 4U;
    static constexpr std::size_t kMaxLogLength = 40U;
    static constexpr std::int32_t kFovRadius = 6;
    static constexpr std::uint8_t kVisCurrentlyVisible = 0x01U;
    static constexpr std::uint8_t kVisExplored = 0x02U;
    static constexpr std::size_t kMaxCheckpointPayloadBytes = 2048U;

    DungeonEngine() noexcept { NewGame(0x2468ACE1U); }

    void NewGame(std::uint32_t seed) noexcept
    {
        m_core = DungeonCoreState{};
        m_core.seed = (seed == 0U) ? 0x9E3779B9U : seed;
        m_core.rngState = m_core.seed;
        for (auto& line : m_log)
        {
            line.clear();
        }
        GenerateFloor();
        PushLog("Entered crypt depth 1.");
    }
    [[nodiscard]] bool StepTurn(MoveAction action) noexcept;
    [[nodiscard]] bool DescendStairs() noexcept
    {
        if (m_core.gameOver != 0U || m_core.playerX != m_core.stairsX ||
            m_core.playerY != m_core.stairsY)
        {
            return false;
        }
        ++m_core.depth;
        m_core.rngState ^= static_cast<std::uint32_t>(m_core.depth) * 0x45D9F3BU;
        m_core.rngState = (m_core.rngState == 0U) ? (m_core.seed ^ m_core.depth) : m_core.rngState;
        GenerateFloor();
        PushLog("Descended deeper into the crypt.");
        return true;
    }
    [[nodiscard]] foundation::Status RenderAscii(std::span<char> output,
                                                 std::uint16_t stride) const noexcept;
    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelope) noexcept;

    [[nodiscard]] bool CheckLineOfSight(std::int32_t ax, std::int32_t ay, std::int32_t bx,
                                        std::int32_t by) const noexcept
    {
        return (ax > bx || (ax == bx && ay > by)) ? CheckRayClear(bx, by, ax, ay)
                                                  : CheckRayClear(ax, ay, bx, by);
    }
    [[nodiscard]] bool IsVisible(std::uint8_t x, std::uint8_t y) const noexcept
    {
        return (x < kMapWidth && y < kMapHeight) &&
               ((m_visibility[CellIndex(x, y)] & kVisCurrentlyVisible) != 0U);
    }
    [[nodiscard]] bool IsExplored(std::uint8_t x, std::uint8_t y) const noexcept
    {
        return (x < kMapWidth && y < kMapHeight) &&
               ((m_visibility[CellIndex(x, y)] & kVisExplored) != 0U);
    }
    [[nodiscard]] TileKind TileAt(std::uint8_t x, std::uint8_t y) const noexcept
    {
        return (x < kMapWidth && y < kMapHeight) ? static_cast<TileKind>(m_tiles[CellIndex(x, y)])
                                                 : TileKind::Wall;
    }
    [[nodiscard]] std::uint8_t PlayerX() const noexcept { return m_core.playerX; }
    [[nodiscard]] std::uint8_t PlayerY() const noexcept { return m_core.playerY; }
    [[nodiscard]] std::int16_t PlayerHp() const noexcept { return m_core.playerHp; }
    [[nodiscard]] std::int16_t PlayerMaxHp() const noexcept { return m_core.playerMaxHp; }
    [[nodiscard]] std::uint32_t PlayerXp() const noexcept { return m_core.playerXp; }
    [[nodiscard]] std::uint16_t PlayerLevel() const noexcept { return m_core.playerLevel; }
    [[nodiscard]] std::uint32_t Gold() const noexcept { return m_core.gold; }
    [[nodiscard]] std::uint16_t Depth() const noexcept { return m_core.depth; }
    [[nodiscard]] std::uint32_t Turns() const noexcept { return m_core.turns; }
    [[nodiscard]] bool IsGameOver() const noexcept { return m_core.gameOver != 0U; }
    [[nodiscard]] std::uint8_t RoomCount() const noexcept { return m_core.roomCount; }
    [[nodiscard]] std::uint8_t EnemyCount() const noexcept { return m_core.enemyCount; }
    [[nodiscard]] std::uint8_t LivingEnemyCount() const noexcept
    {
        std::uint8_t n = 0U;
        for (std::size_t i = 0U; i < m_core.enemyCount; ++i)
        {
            n = static_cast<std::uint8_t>(n + (m_enemies[i].alive != 0U ? 1U : 0U));
        }
        return n;
    }
    [[nodiscard]] std::uint8_t StairsX() const noexcept { return m_core.stairsX; }
    [[nodiscard]] std::uint8_t StairsY() const noexcept { return m_core.stairsY; }
    [[nodiscard]] std::uint8_t LogCount() const noexcept { return m_core.logCount; }
    [[nodiscard]] std::string_view LogEntry(std::size_t index) const noexcept
    {
        return (index < m_core.logCount) ? m_log[index].view() : std::string_view{};
    }

private:
    void GenerateFloor() noexcept;
    void CarveRoom(const RoomRect& room) noexcept
    {
        for (std::uint8_t y = room.y; y < room.y + room.height; ++y)
        {
            for (std::uint8_t x = room.x; x < room.x + room.width; ++x)
            {
                m_tiles[CellIndex(x, y)] = static_cast<std::uint8_t>(TileKind::Floor);
            }
        }
    }
    void CarveCorridor(std::uint8_t x, std::uint8_t y, std::uint8_t bx, std::uint8_t by) noexcept
    {
        while (x != bx || y != by)
        {
            m_tiles[CellIndex(x, y)] = static_cast<std::uint8_t>(TileKind::Floor);
            x = (x != bx) ? static_cast<std::uint8_t>(x + (x < bx ? 1 : -1)) : x;
            y = (x == bx && y != by) ? static_cast<std::uint8_t>(y + (y < by ? 1 : -1)) : y;
        }
        m_tiles[CellIndex(bx, by)] = static_cast<std::uint8_t>(TileKind::Floor);
    }
    void PopulateEntities() noexcept;
    void UpdateVisibility() noexcept
    {
        for (std::uint8_t& v : m_visibility)
        {
            v = static_cast<std::uint8_t>(v & static_cast<std::uint8_t>(~kVisCurrentlyVisible));
        }
        for (std::uint8_t y = 0U; y < kMapHeight; ++y)
        {
            for (std::uint8_t x = 0U; x < kMapWidth; ++x)
            {
                const std::int32_t dx = x - m_core.playerX;
                const std::int32_t dy = y - m_core.playerY;
                if ((dx * dx + dy * dy) <= (kFovRadius * kFovRadius) &&
                    CheckLineOfSight(m_core.playerX, m_core.playerY, x, y))
                {
                    m_visibility[CellIndex(x, y)] = kVisCurrentlyVisible | kVisExplored;
                }
            }
        }
    }
    void PickupLootAtPlayer() noexcept;
    void AttackEnemy(std::size_t idx) noexcept;
    void RunEnemyTurns() noexcept;
    void PushLog(std::string_view message) noexcept
    {
        if (m_core.logCount < kMaxLogEntries)
        {
            (void)m_log[m_core.logCount++].assign(message);
            return;
        }
        for (std::size_t i = 1U; i < kMaxLogEntries; ++i)
        {
            m_log[i - 1U] = m_log[i];
        }
        (void)m_log[kMaxLogEntries - 1U].assign(message);
    }
    [[nodiscard]] std::size_t CellIndex(std::uint8_t x, std::uint8_t y) const noexcept
    {
        return static_cast<std::size_t>(y) * kMapWidth + x;
    }
    [[nodiscard]] std::int32_t FindEnemyAt(std::int32_t x, std::int32_t y) const noexcept
    {
        for (std::size_t i = 0U; i < m_core.enemyCount; ++i)
        {
            if (m_enemies[i].alive != 0U && m_enemies[i].x == x && m_enemies[i].y == y)
            {
                return static_cast<std::int32_t>(i);
            }
        }
        return -1;
    }
    [[nodiscard]] bool CheckRayClear(std::int32_t x0, std::int32_t y0, std::int32_t x1,
                                     std::int32_t y1) const noexcept
    {
        const std::int32_t dx = (x1 >= x0) ? (x1 - x0) : (x0 - x1);
        const std::int32_t dy = -((y1 >= y0) ? (y1 - y0) : (y0 - y1));
        std::int32_t err = dx + dy;
        std::int32_t x = x0;
        std::int32_t y = y0;
        while (!(x == x1 && y == y1))
        {
            if (!(x == x0 && y == y0) && TileAt(static_cast<std::uint8_t>(x),
                                                static_cast<std::uint8_t>(y)) == TileKind::Wall)
            {
                return false;
            }
            const std::int32_t e2 = 2 * err;
            err += (e2 >= dy ? dy : 0) + (e2 <= dx ? dx : 0);
            x += (e2 >= dy) ? (x0 < x1 ? 1 : -1) : 0;
            y += (e2 <= dx) ? (y0 < y1 ? 1 : -1) : 0;
        }
        return true;
    }
    [[nodiscard]] std::uint32_t NextRandom() noexcept
    {
        std::uint32_t x = m_core.rngState;
        x ^= x << 13U;
        x ^= x >> 17U;
        x ^= x << 5U;
        return (m_core.rngState = x);
    }

    DungeonCoreState m_core{};
    std::array<std::uint8_t, kMapCells> m_tiles{};
    std::array<std::uint8_t, kMapCells> m_visibility{};
    std::array<RoomRect, kMaxRooms> m_rooms{};
    std::array<EnemyState, kMaxEnemies> m_enemies{};
    std::array<LootItem, kMaxItems> m_items{};
    std::array<foundation::StaticString<kMaxLogLength>, kMaxLogEntries> m_log{};
};

} // namespace gbx::apps::roguelike
