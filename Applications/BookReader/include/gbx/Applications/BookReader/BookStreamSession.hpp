// Gearbox6 OS | BookReader | Active-view PSRAM workspace. Never allocated on the device stack.
#pragma once
#include "gbx/Applications/BookReader/EpubStreamReader.hpp"

namespace gbx::apps::book_reader
{
class BookStreamSession
{
public:
    [[nodiscard]] foundation::Status Open(IBookStoragePort& storage, const BookCatalogEntry& entry,
                                          BookReaderEngine& engine) noexcept;
    [[nodiscard]] foundation::Status Seek(std::size_t page) noexcept;
    [[nodiscard]] std::string_view Text(std::size_t page) const noexcept;
    [[nodiscard]] std::span<const ChapterEntry> Chapters() const noexcept
    {
        return std::span{m_chapters}.first(m_chapterCount);
    }

private:
    // Render these exact rows. No second wrapping pass in the view.
    static constexpr std::size_t kColumns = 38, kRows = 6, kPageBytes = kRows * (4 * kColumns + 1);
    static constexpr std::size_t kCachedPages = 8;
    struct Anchor
    {
        std::uint32_t offset{};
        bool continued{};
    };
    BookFileWindow m_file{};
    EpubStreamReader m_zip{};
    std::array<std::uint32_t, EpubStreamReader::kMaxSpine> m_firstPages{};
    std::array<ChapterEntry, 192> m_chapters{};
    std::array<Anchor, 512> m_anchors{};
    std::array<std::array<char, kPageBytes>, kCachedPages> m_cache{};
    std::array<std::size_t, kCachedPages> m_sizes{};
    std::array<char, 4 * kColumns> m_line{};
    std::array<char, 32> m_token{};
    std::size_t m_chapterCount{}, m_stride{}, m_page{}, m_first{}, m_total{};
    std::size_t m_columns{}, m_bytes{}, m_rows{}, m_tokenSize{};
    std::uint32_t m_crc{}, m_offset{}, m_rowStart{};
    bool m_index{}, m_archive{}, m_markup{}, m_continued{}, m_tag{}, m_entity{}, m_skip{};
    foundation::Status m_error{};
    void ResetLayout(std::size_t page) noexcept;
    void FinishPage() noexcept;
    void FinishRow(bool continued) noexcept;
    void AddChapter(std::string_view title) noexcept;
    void StoreAnchor() noexcept;
    void Character(char ch) noexcept;
    void Markup(char ch) noexcept;
    void EndTag() noexcept;
    static bool Feed(void* ctx, std::uint8_t byte) noexcept;
    [[nodiscard]] foundation::Status Scan(std::size_t target) noexcept;
    [[nodiscard]] foundation::Status ScanSpine(std::size_t target) noexcept;
};
} // namespace gbx::apps::book_reader
