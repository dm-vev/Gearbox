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

enum class Locale : std::uint8_t
{
    English = 0U,
    Russian = 1U,
};

enum class AppCategory : std::uint8_t
{
    Core = 0U,
    Communication = 1U,
    Productivity = 2U,
    Tools = 3U,
    Media = 4U,
    Games = 5U,
};

struct AppCatalogEntry
{
    std::string_view id{};
    std::string_view titleEn{};
    std::string_view titleRu{};
    char shortcut{'\0'};
    AppCategory category{AppCategory::Core};
    std::uint16_t unreadCount{0U};
    bool installed{true};
};

struct SearchResult
{
    std::size_t catalogIndex{0U};
    std::uint16_t score{0U};
};

class LauncherModel
{
public:
    static constexpr std::size_t kGridColumns = 4U;
    static constexpr std::size_t kCatalogSize = 18U;
    static constexpr std::size_t kMaxQueryBytes = 64U;
    static constexpr std::size_t kMaxPayloadBytes = 1024U;
    static constexpr std::uint32_t kCheckpointMagic = 0x4C4E4348U;
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;

    LauncherModel() noexcept;

    [[nodiscard]] std::size_t EntryCount() const noexcept { return m_catalog.size(); }
    [[nodiscard]] const AppCatalogEntry* EntryAt(std::size_t index) const noexcept;
    [[nodiscard]] const AppCatalogEntry* FindById(std::string_view appId) const noexcept;
    [[nodiscard]] const AppCatalogEntry* FindByShortcut(char key) const noexcept;

    void SetLocale(Locale locale) noexcept { m_locale = locale; }
    [[nodiscard]] Locale CurrentLocale() const noexcept { return m_locale; }
    [[nodiscard]] std::string_view TitleFor(std::size_t index) const noexcept;

    void MoveCursor(std::int32_t deltaCol, std::int32_t deltaRow) noexcept;
    [[nodiscard]] std::size_t SelectedIndex() const noexcept { return m_selectedIndex; }
    [[nodiscard]] std::size_t SelectedRow() const noexcept
    {
        return m_selectedIndex / kGridColumns;
    }
    [[nodiscard]] std::size_t SelectedColumn() const noexcept
    {
        return m_selectedIndex % kGridColumns;
    }
    [[nodiscard]] gbx::foundation::Status SelectIndex(std::size_t index) noexcept;

    [[nodiscard]] gbx::foundation::Status SetUnreadCount(std::string_view appId,
                                                         std::uint16_t count) noexcept;
    [[nodiscard]] std::uint32_t TotalUnreadCount() const noexcept;

    [[nodiscard]] gbx::foundation::Status SetSearchQuery(std::string_view query) noexcept;
    [[nodiscard]] std::string_view SearchQuery() const noexcept { return m_searchQuery.view(); }
    [[nodiscard]] std::size_t Search(std::string_view query,
                                     std::span<SearchResult> outResults) const noexcept;

    [[nodiscard]] gbx::foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination) const noexcept;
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
