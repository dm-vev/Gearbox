// Gearbox6 OS | BookReader | Index once, then seek by sparse text offsets or ZIP spine member.
#include "gbx/Applications/BookReader/BookStreamSession.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::apps::book_reader
{
using foundation::Crc32;
using foundation::Status;
using foundation::StatusCode;

void BookStreamSession::ResetLayout(std::size_t page) noexcept
{
    m_page = page;
    m_bytes = m_columns = m_rows = m_tokenSize = 0;
    m_tag = m_entity = m_skip = m_continued = false;
    m_error = Status::ok();
    m_sizes.fill(0);
}

void BookStreamSession::StoreAnchor() noexcept
{
    if (m_page % m_stride)
        return;
    if (m_page / m_stride == m_anchors.size())
    {
        for (std::size_t i = 0; i < m_anchors.size() / 2; ++i)
            m_anchors[i] = m_anchors[2 * i];
        m_stride *= 2;
    }
    m_anchors[m_page / m_stride] = {m_rowStart, m_continued};
}

void BookStreamSession::AddChapter(std::string_view title) noexcept
{
    if (!m_index || title.empty())
        return;
    if (m_chapterCount == m_chapters.size())
    {
        m_error = StatusCode::QuotaExceeded;
        return;
    }
    auto& ch = m_chapters[m_chapterCount++];
    (void)ch.title.assign(title);
    ch.startByte = m_rowStart;
    ch.pageIndex = static_cast<std::uint32_t>(m_page);
}

void BookStreamSession::FinishPage() noexcept
{
    if (m_rows)
        ++m_page;
    m_rows = 0;
}

void BookStreamSession::FinishRow(bool continued) noexcept
{
    const std::string_view row{m_line.data(), m_bytes};
    if (!m_continued)
    {
        auto title = foundation::AsciiText::TrimWhitespace(row);
        auto hashes = title.find_first_not_of('#');
        if (hashes >= 1 && hashes <= 6 && hashes < title.size() && title[hashes] == ' ')
            title.remove_prefix(hashes + 1);
        else if (!title.starts_with("Chapter ") && !title.starts_with("CHAPTER ") &&
                 !title.starts_with("Глава "))
            title = {};
        if (!title.empty())
        {
            FinishPage();
            AddChapter(title);
        }
    }
    if (!m_rows && m_index && !m_markup)
        StoreAnchor();
    if (m_page >= m_first && m_page - m_first < kCachedPages)
    {
        const auto slot = m_page - m_first;
        auto& used = m_sizes[slot];
        std::copy_n(row.data(), row.size(), m_cache[slot].data() + used);
        used += row.size();
        m_cache[slot][used++] = '\n';
    }
    m_continued = continued;
    m_columns = m_bytes = 0;
    if (++m_rows == kRows)
        FinishPage();
}

void BookStreamSession::Character(char ch) noexcept
{
    if (ch == '\r')
        return;
    if (ch == '\n')
    {
        if (!m_bytes)
            m_rowStart = m_offset;
        FinishRow(false);
        return;
    }
    if (!foundation::utf8::is_continuation_byte(static_cast<std::uint8_t>(ch)))
    {
        if (m_columns == kColumns)
            FinishRow(true);
        ++m_columns;
    }
    if (!m_bytes)
        m_rowStart = m_offset;
    if (m_bytes == m_line.size())
        m_error = StatusCode::MalformedPayload;
    else
        m_line[m_bytes++] = ch;
}

void BookStreamSession::EndTag() noexcept
{
    std::string_view token{m_token.data(), m_tokenSize};
    std::array<char, 16> name{};
    const std::string_view tag{name.data(), BookXmlStreamer::ExtractTagName(token, name)};
    const bool close = token.starts_with('/');
    if (tag == "script" || tag == "style" || tag == "binary" || tag == "head")
        m_skip = !close;
    else if (!m_skip && (BookXmlStreamer::IsBlockTag(tag) || BookXmlStreamer::IsHeadingTag(tag)))
    {
        if (m_bytes)
            FinishRow(false);
        if (!close && BookXmlStreamer::IsHeadingTag(tag))
        {
            Character('#');
            Character(' ');
        }
    }
}

void BookStreamSession::Markup(char ch) noexcept
{
    if (m_tag)
    {
        if (ch == '>')
        {
            EndTag();
            m_tag = false;
        }
        else if (m_tokenSize < m_token.size())
            m_token[m_tokenSize++] = ch;
        return;
    }
    if (m_entity)
    {
        if (ch != '<' && m_tokenSize < m_token.size())
        {
            m_token[m_tokenSize++] = ch;
            if (ch != ';')
                return;
        }
        char decoded{};
        const std::string_view entity{m_token.data(), m_tokenSize};
        if (BookXmlStreamer::DecodeEntity(entity, 0, decoded) > 1)
            Character(decoded);
        else
            for (char c : entity)
                Character(c);
        m_entity = false;
        if (ch == ';')
            return;
    }
    if (ch == '<')
    {
        m_tag = true;
        m_tokenSize = 0;
    }
    else if (!m_skip && ch == '&')
    {
        m_entity = true;
        m_tokenSize = 1;
        m_token[0] = '&';
    }
    else if (!m_skip && (ch != '\n' || m_bytes))
        Character(ch);
}

bool BookStreamSession::Feed(void* ctx, std::uint8_t byte) noexcept
{
    auto& s = *static_cast<BookStreamSession*>(ctx);
    if (s.m_index)
        s.m_crc = Crc32::Update(s.m_crc, {&byte, 1});
    if (s.m_markup)
        s.Markup(static_cast<char>(byte));
    else
        s.Character(static_cast<char>(byte));
    return s.m_error.is_ok();
}

Status BookStreamSession::ScanSpine(std::size_t target) noexcept
{
    std::size_t i = 0;
    if (!m_index)
        while (i + 1 < m_zip.Count() && m_firstPages[i + 1] <= target)
            ++i;
    ResetLayout(m_index ? 0 : m_firstPages[i]);
    for (; i < m_zip.Count() && (m_index || m_page < m_first + kCachedPages); ++i)
    {
        const auto first = m_page;
        const auto chapters = m_chapterCount;
        if (m_index)
            m_firstPages[i] = static_cast<std::uint32_t>(first);
        m_offset = static_cast<std::uint32_t>(i);
        const auto st = m_zip.Stream(m_file, i, this, Feed);
        if (!m_error.is_ok())
            return m_error;
        if (!st.is_ok())
            return st;
        if (m_tag || m_entity || m_skip)
            return StatusCode::MalformedPayload;
        if (m_bytes)
            FinishRow(false);
        if (m_index && chapters == m_chapterCount && (m_rows || first < m_page))
        {
            foundation::StaticString<31> label;
            (void)label.assign("Section ");
            (void)label.append_unsigned(i + 1);
            AddChapter(label.view());
            if (!m_error.is_ok())
                return m_error;
            m_chapters[chapters].pageIndex = static_cast<std::uint32_t>(first);
        }
        FinishPage();
    }
    return m_error;
}

Status BookStreamSession::Scan(std::size_t target) noexcept
{
    m_file.Invalidate();
    if (m_archive)
        return ScanSpine(target);
    auto anchor = m_index || m_markup ? 0U : target / m_stride;
    ResetLayout(anchor * m_stride);
    m_continued = m_anchors[anchor].continued;
    for (m_offset = m_anchors[anchor].offset; m_offset < m_file.Size(); ++m_offset)
    {
        std::uint8_t byte{};
        if (!m_file.Byte(m_offset, byte))
            return m_file.Error();
        if (!Feed(this, byte))
            return m_error;
        if (!m_index && m_page >= m_first + kCachedPages)
            return Status::ok();
    }
    if (m_bytes)
        FinishRow(false);
    FinishPage();
    return m_error;
}

Status BookStreamSession::Open(IBookStoragePort& storage, const BookCatalogEntry& entry,
                               BookReaderEngine& engine) noexcept
{
    // A failed replacement must not leave chapter indices from the previous stream.
    m_chapterCount = 0;
    engine.BindStream(*this, {}, 0, 0);
    m_file.Bind(storage, entry);
    m_markup = entry.format == BookFormat::EpubXhtml || entry.format == BookFormat::Fb2Xml;
    std::array<std::uint8_t, 4> magic{};
    m_archive = m_markup && m_file.Read(0, magic) && EpubZipExtractor::IsZipArchive(magic);
    if (!m_file.Error().is_ok())
        return m_file.Error();
    if (m_archive)
    {
        if (auto st = m_zip.Index(m_file); !st.is_ok())
            return st;
    }
    m_index = true;
    m_first = m_total = m_chapterCount = 0;
    m_stride = 1;
    m_anchors[0] = {};
    auto path = entry.path.view();
    m_crc = Crc32::Update(Crc32::kInitialSeed,
                          {reinterpret_cast<const std::uint8_t*>(path.data()), path.size()});
    if (auto st = Scan(0); !st.is_ok())
        return st;
    m_index = false;
    m_total = m_page;
    if (!m_total)
        return StatusCode::MalformedPayload;
    engine.BindStream(*this, entry.filename.view(), m_total, Crc32::Finalize(m_crc));
    return Status::ok();
}

Status BookStreamSession::Seek(std::size_t page) noexcept
{
    if (page >= m_total)
        return StatusCode::OutOfRange;
    if (!Text(page).empty())
        return Status::ok();
    m_first = page > 1 ? page - 1 : 0;
    auto st = Scan(m_first);
    if (!st.is_ok() || Text(page).empty())
    {
        m_sizes.fill(0);
        return st.is_ok() ? Status{StatusCode::InputOutputError} : st;
    }
    return st;
}

std::string_view BookStreamSession::Text(std::size_t page) const noexcept
{
    if (page < m_first || page - m_first >= kCachedPages)
        return {};
    return {m_cache[page - m_first].data(), m_sizes[page - m_first]};
}
} // namespace gbx::apps::book_reader
