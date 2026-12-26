/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   LauncherModel.cpp
 *
 * Implements the default 18-app catalog, clamped 4-column cursor navigation,
 * tiered search scoring, and CRC-sealed checkpoint serialization.
 */

#include "gbx/Applications/Launcher/LauncherModel.hpp"

#include <algorithm>

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::apps::launcher
{

namespace
{

using namespace gbx::foundation;

constexpr std::uint16_t kScoreExact = 1000U;
constexpr std::uint16_t kScoreShortcut = 900U;
constexpr std::uint16_t kScorePrefix = 700U;
constexpr std::uint16_t kScoreSubstring = 400U;

[[nodiscard]] bool StartsWithIgnoreCase(std::string_view text, std::string_view prefix) noexcept
{
    return prefix.size() <= text.size() &&
           AsciiText::EqualsIgnoreCase(text.substr(0U, prefix.size()), prefix);
}

[[nodiscard]] std::array<AppCatalogEntry, LauncherModel::kCatalogSize> MakeDefaultCatalog() noexcept
{
    return {{
        {"gbx.mesh", "Mesh", "Mesh", 'M', AppCategory::Communication, 0U, true},
        {"gbx.telegram", "Telegram", "Телеграм", 'T', AppCategory::Communication, 0U, true},
        {"gbx.mail", "Mail", "Почта", 'E', AppCategory::Communication, 0U, true},
        {"gbx.rss", "RSS Reader", "RSS", 'R', AppCategory::Communication, 0U, true},
        {"gbx.ai", "AI Chat", "ИИ-чат", 'A', AppCategory::Productivity, 0U, true},
        {"gbx.maps", "Maps", "Карты", 'G', AppCategory::Tools, 0U, true},
        {"gbx.shell", "Shell", "Терминал", 'S', AppCategory::Tools, 0U, true},
        {"gbx.ssh", "SSH Client", "SSH", 'C', AppCategory::Tools, 0U, true},
        {"gbx.files", "Files", "Файлы", 'F', AppCategory::Tools, 0U, true},
        {"gbx.notes", "Notes", "Заметки", 'N', AppCategory::Productivity, 0U, true},
        {"gbx.books", "Books", "Книги", 'B', AppCategory::Media, 0U, true},
        {"gbx.calendar", "Calendar", "Календарь", 'D', AppCategory::Productivity, 0U, true},
        {"gbx.contacts", "Contacts", "Контакты", 'O', AppCategory::Productivity, 0U, true},
        {"gbx.vault", "Vault", "Сейф", 'V', AppCategory::Core, 0U, true},
        {"gbx.totp", "2FA TOTP", "2FA коды", 'K', AppCategory::Core, 0U, true},
        {"gbx.profiles", "Profiles", "Профили", 'P', AppCategory::Core, 0U, true},
        {"gbx.music", "Music", "Музыка", 'U', AppCategory::Media, 0U, true},
        {"gbx.games", "Games", "Игры", 'L', AppCategory::Games, 0U, true},
    }};
}

} // namespace

LauncherModel::LauncherModel() noexcept
    : m_catalog(MakeDefaultCatalog())
{
}

const AppCatalogEntry* LauncherModel::EntryAt(std::size_t index) const noexcept
{
    return (index < m_catalog.size()) ? &m_catalog[index] : nullptr;
}

const AppCatalogEntry* LauncherModel::FindById(std::string_view appId) const noexcept
{
    const std::int32_t idx = FindIndexById(appId);
    return (idx >= 0) ? &m_catalog[static_cast<std::size_t>(idx)] : nullptr;
}

const AppCatalogEntry* LauncherModel::FindByShortcut(char key) const noexcept
{
    const char target = AsciiText::ToUpper(key);
    for (const auto& entry : m_catalog)
    {
        if (entry.shortcut != '\0' && AsciiText::ToUpper(entry.shortcut) == target)
        {
            return &entry;
        }
    }
    return nullptr;
}

std::string_view LauncherModel::TitleFor(std::size_t index) const noexcept
{
    if (index >= m_catalog.size())
    {
        return {};
    }
    return (m_locale == Locale::Russian) ? m_catalog[index].titleRu : m_catalog[index].titleEn;
}

void LauncherModel::MoveCursor(std::int32_t deltaCol, std::int32_t deltaRow) noexcept
{
    const std::int64_t maxIndex = static_cast<std::int64_t>(m_catalog.size() - 1U);
    const std::int64_t rowCount =
        static_cast<std::int64_t>((m_catalog.size() + kGridColumns - 1U) / kGridColumns);
    const std::int64_t col = std::clamp<std::int64_t>(
        static_cast<std::int64_t>(SelectedColumn()) + static_cast<std::int64_t>(deltaCol), 0,
        static_cast<std::int64_t>(kGridColumns - 1U));
    const std::int64_t row = std::clamp<std::int64_t>(static_cast<std::int64_t>(SelectedRow()) +
                                                          static_cast<std::int64_t>(deltaRow),
                                                      0, rowCount - 1);
    // Clamp final row*cols+col to maxIndex because the last grid row may be partially filled.
    m_selectedIndex = static_cast<std::size_t>(
        std::min(row * static_cast<std::int64_t>(kGridColumns) + col, maxIndex));
}

Status LauncherModel::SelectIndex(std::size_t index) noexcept
{
    if (index >= m_catalog.size())
    {
        return Status{StatusCode::OutOfRange};
    }
    m_selectedIndex = index;
    return Status::ok();
}

Status LauncherModel::SetUnreadCount(std::string_view appId, std::uint16_t count) noexcept
{
    const std::int32_t idx = FindIndexById(appId);
    if (idx < 0)
    {
        return Status{StatusCode::NotFound};
    }
    m_catalog[static_cast<std::size_t>(idx)].unreadCount = count;
    return Status::ok();
}

std::uint32_t LauncherModel::TotalUnreadCount() const noexcept
{
    std::uint32_t total = 0U;
    for (const auto& entry : m_catalog)
    {
        total += entry.unreadCount;
    }
    return total;
}

Status LauncherModel::SetSearchQuery(std::string_view query) noexcept
{
    if (query.size() > kMaxQueryBytes)
    {
        return Status{StatusCode::OutOfRange};
    }
    return m_searchQuery.assign(query) ? Status::ok() : Status{StatusCode::BufferTooSmall};
}

std::uint16_t LauncherModel::ComputeSearchScore(const AppCatalogEntry& entry,
                                                std::string_view query) const noexcept
{
    std::uint16_t base = 0U;
    if (AsciiText::EqualsIgnoreCase(entry.titleEn, query) || entry.titleRu == query ||
        AsciiText::EqualsIgnoreCase(entry.id, query))
    {
        base = kScoreExact;
    }
    else if (query.size() == 1U &&
             AsciiText::ToUpper(entry.shortcut) == AsciiText::ToUpper(query[0]))
    {
        base = kScoreShortcut;
    }
    else if (StartsWithIgnoreCase(entry.titleEn, query) || entry.titleRu.starts_with(query) ||
             StartsWithIgnoreCase(entry.id, query))
    {
        base = kScorePrefix;
    }
    else if (AsciiText::ContainsIgnoreCase(entry.titleEn, query) ||
             entry.titleRu.find(query) != std::string_view::npos ||
             AsciiText::ContainsIgnoreCase(entry.id, query))
    {
        base = kScoreSubstring;
    }
    else
    {
        return 0U;
    }
    // Favor installed apps and cap unread boost at 5 so exact/prefix tiers always dominate.
    const std::uint16_t unreadBoost = std::min<std::uint16_t>(entry.unreadCount, 5U);
    return static_cast<std::uint16_t>(base + (entry.installed ? 10U : 0U) + unreadBoost);
}

std::size_t LauncherModel::Search(std::string_view query,
                                  std::span<SearchResult> outResults) const noexcept
{
    const std::string_view trimmed = AsciiText::TrimWhitespace(query);
    if (trimmed.empty() || outResults.empty())
    {
        return 0U;
    }
    std::array<SearchResult, kCatalogSize> ranked{};
    std::size_t count = 0U;
    for (std::size_t i = 0U; i < m_catalog.size(); ++i)
    {
        const std::uint16_t score = ComputeSearchScore(m_catalog[i], trimmed);
        if (score == 0U)
        {
            continue;
        }
        std::size_t insertPos = count;
        while (insertPos > 0U && ranked[insertPos - 1U].score < score)
        {
            ranked[insertPos] = ranked[insertPos - 1U];
            --insertPos;
        }
        ranked[insertPos] = SearchResult{i, score};
        ++count;
    }
    const std::size_t emitCount = std::min(count, outResults.size());
    for (std::size_t i = 0U; i < emitCount; ++i)
    {
        outResults[i] = ranked[i];
    }
    return emitCount;
}

Expected<std::size_t>
LauncherModel::SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept
{
    std::array<std::uint8_t, kMaxPayloadBytes> payload{};
    BinaryWriter writer{payload};
    bool ok = writer.WriteU8(static_cast<std::uint8_t>(m_locale)).is_ok() &&
              writer.WriteU16(static_cast<std::uint16_t>(m_selectedIndex)).is_ok() &&
              writer.WriteLengthPrefixedString(m_searchQuery.view()).is_ok() &&
              writer.WriteU16(static_cast<std::uint16_t>(m_catalog.size())).is_ok();
    for (const auto& entry : m_catalog)
    {
        ok = ok && writer.WriteLengthPrefixedString(entry.id).is_ok() &&
             writer.WriteU16(entry.unreadCount).is_ok();
    }
    if (!ok)
    {
        return unexpected(writer.GetStatus());
    }
    return CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion,
                                    writer.WrittenSpan(), destination);
}

Status LauncherModel::RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept
{
    const auto payload =
        CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchemaVersion, envelopeBytes);
    if (!payload.has_value())
    {
        return payload.error();
    }
    BinaryReader reader{payload.value()};
    const auto localeRaw = reader.ReadU8();
    const auto selectedRaw = reader.ReadU16();
    const auto queryRaw = reader.ReadLengthPrefixedString();
    const auto badgeCountRaw = reader.ReadU16();
    if (!localeRaw.has_value() || !selectedRaw.has_value() || !queryRaw.has_value() ||
        !badgeCountRaw.has_value())
    {
        return Status{StatusCode::CheckpointCorrupt};
    }
    if (localeRaw.value() > static_cast<std::uint8_t>(Locale::Russian) ||
        selectedRaw.value() >= m_catalog.size() || queryRaw.value().size() > kMaxQueryBytes ||
        badgeCountRaw.value() > m_catalog.size())
    {
        return Status{StatusCode::MalformedPayload};
    }
    std::array<std::uint16_t, kCatalogSize> nextBadges{};
    for (std::uint16_t i = 0U; i < badgeCountRaw.value(); ++i)
    {
        const auto appId = reader.ReadLengthPrefixedString();
        const auto unread = reader.ReadU16();
        if (!appId.has_value() || !unread.has_value())
        {
            return Status{StatusCode::CheckpointCorrupt};
        }
        const std::int32_t idx = FindIndexById(appId.value());
        if (idx < 0)
        {
            return Status{StatusCode::MalformedPayload};
        }
        nextBadges[static_cast<std::size_t>(idx)] = unread.value();
    }
    if (!reader.IsAtEnd())
    {
        return Status{StatusCode::CheckpointCorrupt};
    }
    // Commit staged state only after full envelope decoding and trailing-byte check pass.
    m_locale = static_cast<Locale>(localeRaw.value());
    m_selectedIndex = selectedRaw.value();
    if (!m_searchQuery.assign(queryRaw.value()))
    {
        return Status{StatusCode::BufferTooSmall};
    }
    for (std::size_t i = 0U; i < m_catalog.size(); ++i)
    {
        m_catalog[i].unreadCount = nextBadges[i];
    }
    return Status::ok();
}

std::int32_t LauncherModel::FindIndexById(std::string_view appId) const noexcept
{
    for (std::size_t i = 0U; i < m_catalog.size(); ++i)
    {
        if (m_catalog[i].id == appId)
        {
            return static_cast<std::int32_t>(i);
        }
    }
    return -1;
}

} // namespace gbx::apps::launcher
