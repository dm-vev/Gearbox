// Gearbox6 OS | BookReader | Seekable ZIP input and OPF spine in caller-owned memory.
#pragma once

#include "gbx/Applications/BookReader/BookLibraryVfs.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::apps::book_reader
{
class BookFileWindow
{
public:
    void Bind(IBookStoragePort& port, const BookCatalogEntry& book) noexcept;
    [[nodiscard]] bool Read(std::uint32_t offset, std::span<std::uint8_t> dst) noexcept;
    [[nodiscard]] bool Byte(std::uint32_t offset, std::uint8_t& value) noexcept;
    [[nodiscard]] std::uint32_t Size() const noexcept { return m_length; }
    [[nodiscard]] foundation::Status Error() const noexcept { return m_error; }
    void Invalidate() noexcept
    {
        m_valid = 0;
        m_error = foundation::Status::ok();
    }

private:
    IBookStoragePort* m_port{};
    foundation::StaticString<64> m_path{};
    std::array<std::uint8_t, 4096> m_buffer{};
    std::uint32_t m_length{}, m_start{};
    std::size_t m_valid{};
    foundation::Status m_error{};
};

struct EpubEntry
{
    std::uint32_t offset{}, compressed{}, unpacked{}, crc{};
    std::uint16_t method{};
};

class EpubStreamReader
{
public:
    using Sink = bool (*)(void*, std::uint8_t) noexcept;
    static constexpr std::size_t kMaxSpine = 160;
    [[nodiscard]] foundation::Status Index(BookFileWindow& file) noexcept;
    [[nodiscard]] foundation::Status Stream(BookFileWindow& file, std::size_t index, void* ctx,
                                            Sink sink) noexcept;
    [[nodiscard]] std::size_t Count() const noexcept { return m_count; }

private:
    [[nodiscard]] bool Directory(BookFileWindow& file) noexcept;
    [[nodiscard]] bool Find(BookFileWindow& file, std::string_view name,
                            EpubEntry& entry) const noexcept;
    [[nodiscard]] foundation::Status Extract(BookFileWindow& file, const EpubEntry& entry,
                                             void* ctx, Sink sink) noexcept;
    [[nodiscard]] bool Tag(std::string_view tag) noexcept;
    [[nodiscard]] static bool Metadata(void* ctx, std::uint8_t byte) noexcept;
    std::array<std::uint8_t, 32768> m_history{};
    std::array<EpubEntry, kMaxSpine> m_spine{};
    struct ManifestItem
    {
        std::uint32_t key{};
        EpubEntry entry{};
    };
    std::array<ManifestItem, kMaxSpine> m_manifest{};
    std::size_t m_count{}, m_items{};
    std::uint32_t m_cd{}, m_end{};
    std::array<char, 128> m_opf{};
    std::size_t m_opfSize{};
    std::array<char, 768> m_tag{};
    std::size_t m_used{};
    BookFileWindow* m_file{};
    bool m_container{}, m_inside{}, m_inSpine{};
};
} // namespace gbx::apps::book_reader
