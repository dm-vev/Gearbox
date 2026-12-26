/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 4 — Applications (World1)
 * Module: GbxApplications
 * File:   LauncherModel.hpp
 *
 * Declares the zero-heap launcher catalog model managing the 4-column app grid,
 * EN/RU localization, unread badges, scored incremental search, and CRC-sealed
 * checkpoint persistence.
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

namespace gbx::apps::launcher
{

/// Supported UI display locales for launcher catalog titles.
enum class Locale : std::uint8_t
{
    English = 0U,
    Russian = 1U,
};

/// Logical grouping assigned to each launcher catalog entry.
enum class AppCategory : std::uint8_t
{
    Core = 0U,
    Communication = 1U,
    Productivity = 2U,
    Tools = 3U,
    Media = 4U,
    Games = 5U,
};

/// Static catalog metadata and runtime unread badge count for one application.
struct AppCatalogEntry
{
    std::string_view id{};                   ///< Reverse-DNS package identifier.
    std::string_view titleEn{};              ///< English display title.
    std::string_view titleRu{};              ///< Russian display title.
    char shortcut{'\0'};                     ///< Optional single-letter keyboard shortcut.
    AppCategory category{AppCategory::Core}; ///< Logical category group.
    std::uint16_t unreadCount{0U};           ///< Live unread badge counter.
    bool installed{true};                    ///< True when the package is available locally.
};

/// Scored match returned by LauncherModel::Search.
struct SearchResult
{
    std::size_t catalogIndex{0U}; ///< Index into the fixed launcher catalog.
    std::uint16_t score{0U};      ///< Higher scores rank earlier.
};

/// Zero-heap home grid catalog, shortcut lookup, ranked search, and checkpoint model.
class LauncherModel
{
public:
    static constexpr std::size_t kGridColumns = 4U;
    static constexpr std::size_t kCatalogSize = 18U;
    static constexpr std::size_t kMaxQueryBytes = 64U;
    static constexpr std::size_t kMaxPayloadBytes = 1024U;
    static constexpr std::uint32_t kCheckpointMagic = 0x4C4E4348U;
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;

    /// Initializes the built-in 18-entry application catalog.
    LauncherModel() noexcept;

    /// Returns the total number of entries in the catalog.
    [[nodiscard]] std::size_t EntryCount() const noexcept { return m_catalog.size(); }
    /// Returns the catalog entry at @p index, or nullptr if out of range.
    [[nodiscard]] const AppCatalogEntry* EntryAt(std::size_t index) const noexcept;
    /// Looks up a catalog entry by exact package ID.
    [[nodiscard]] const AppCatalogEntry* FindById(std::string_view appId) const noexcept;
    /// Looks up a catalog entry by case-insensitive single-letter shortcut.
    [[nodiscard]] const AppCatalogEntry* FindByShortcut(char key) const noexcept;

    /// Selects the active locale used by TitleFor.
    void SetLocale(Locale locale) noexcept { m_locale = locale; }
    /// Returns the currently active locale.
    [[nodiscard]] Locale CurrentLocale() const noexcept { return m_locale; }
    /// Returns the localized title for catalog @p index.
    [[nodiscard]] std::string_view TitleFor(std::size_t index) const noexcept;

    /// Moves the 4-column grid cursor by (@p deltaCol, @p deltaRow), clamped to catalog bounds.
    void MoveCursor(std::int32_t deltaCol, std::int32_t deltaRow) noexcept;
    /// Returns the selected flat catalog index.
    [[nodiscard]] std::size_t SelectedIndex() const noexcept { return m_selectedIndex; }
    /// Returns the selected zero-based grid row.
    [[nodiscard]] std::size_t SelectedRow() const noexcept
    {
        return m_selectedIndex / kGridColumns;
    }
    /// Returns the selected zero-based grid column.
    [[nodiscard]] std::size_t SelectedColumn() const noexcept
    {
        return m_selectedIndex % kGridColumns;
    }
    /// Sets the selected catalog index directly if within bounds.
    [[nodiscard]] gbx::foundation::Status SelectIndex(std::size_t index) noexcept;

    /// Updates the unread badge count for @p appId.
    [[nodiscard]] gbx::foundation::Status SetUnreadCount(std::string_view appId,
                                                         std::uint16_t count) noexcept;
    /// Sums unread badge counts across all catalog entries.
    [[nodiscard]] std::uint32_t TotalUnreadCount() const noexcept;

    /// Stores the active search query string (max kMaxQueryBytes).
    [[nodiscard]] gbx::foundation::Status SetSearchQuery(std::string_view query) noexcept;
    /// Returns the currently stored search query string.
    [[nodiscard]] std::string_view SearchQuery() const noexcept { return m_searchQuery.view(); }
    /// Ranks catalog matches for @p query into @p outResults by descending score.
    [[nodiscard]] std::size_t Search(std::string_view query,
                                     std::span<SearchResult> outResults) const noexcept;

    /// Serializes locale, cursor selection, search query, and unread badges into a checkpoint.
    [[nodiscard]] gbx::foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
    /// Validates and restores launcher state from a CRC-verified checkpoint envelope.
    [[nodiscard]] gbx::foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept;

private:
    [[nodiscard]] std::uint16_t ComputeSearchScore(const AppCatalogEntry& entry,
                                                   std::string_view query) const noexcept;
    [[nodiscard]] std::int32_t FindIndexById(std::string_view appId) const noexcept;

    std::array<AppCatalogEntry, kCatalogSize> m_catalog{};
    gbx::foundation::StaticString<kMaxQueryBytes> m_searchQuery{};
    Locale m_locale{Locale::English};
    std::size_t m_selectedIndex{0U};
};

} // namespace gbx::apps::launcher
