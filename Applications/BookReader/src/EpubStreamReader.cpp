// Gearbox6 OS | BookReader | ZIP offsets always refer to the complete file.
#include "gbx/Applications/BookReader/EpubStreamReader.hpp"

namespace gbx::apps::book_reader
{
using foundation::Crc32;
using foundation::read_little_endian_u16;
using foundation::read_little_endian_u32;
using foundation::Status;
using foundation::StatusCode;

void BookFileWindow::Bind(IBookStoragePort& port, const BookCatalogEntry& book) noexcept
{
    Invalidate();
    m_port = &port;
    m_path = book.path;
    m_length = book.sizeBytes;
}

bool BookFileWindow::Byte(std::uint32_t offset, std::uint8_t& value) noexcept
{
    if (offset >= m_length)
        return false;
    if (offset < m_start || offset - m_start >= m_valid)
    {
        m_start = offset - (offset % static_cast<std::uint32_t>(m_buffer.size()));
        m_valid = 0;
        const auto wanted = std::min<std::size_t>(m_length - m_start, m_buffer.size());
        while (m_valid < wanted)
        {
            auto dst = std::span{m_buffer}.subspan(m_valid, wanted - m_valid);
            const auto n = m_port->ReadAt(m_path.view(), m_start + m_valid, dst);
            if (!n && n.error().code() == StatusCode::NotSupported && m_start == 0 && m_valid &&
                m_length <= m_buffer.size())
            {
                // A legacy single-read port may only have an estimated catalog length.
                m_length = static_cast<std::uint32_t>(m_valid);
                break;
            }
            if (!n || *n == 0 || *n > dst.size())
            {
                m_error = n ? Status{StatusCode::InputOutputError} : n.error();
                return false;
            }
            m_valid += *n;
        }
    }
    value = m_buffer[offset - m_start];
    return true;
}

bool BookFileWindow::Read(std::uint32_t offset, std::span<std::uint8_t> dst) noexcept
{
    if (offset > m_length || dst.size() > m_length - offset)
        return false;
    for (auto& b : dst)
        if (!Byte(offset++, b))
            return false;
    return true;
}

bool EpubStreamReader::Directory(BookFileWindow& file) noexcept
{
    const auto length = file.Size();
    if (length < 22)
        return false;
    const auto first = length - std::min<std::uint32_t>(length, 65557U);
    for (auto pos = length - 22U;; --pos)
    {
        std::uint8_t b{};
        if (!file.Byte(pos, b))
            return false;
        if (b == 'P')
        {
            std::array<std::uint8_t, 22> h{};
            if (!file.Read(pos, h))
                return false;
            if (read_little_endian_u32(h.data()) == 0x06054B50U &&
                read_little_endian_u16(h.data() + 20) == length - pos - 22U &&
                read_little_endian_u32(h.data() + 4) == 0U)
            {
                m_cd = read_little_endian_u32(h.data() + 16);
                auto size = read_little_endian_u32(h.data() + 12);
                if (m_cd <= pos && size <= pos - m_cd)
                {
                    m_end = m_cd + size;
                    return true;
                }
            }
        }
        if (pos == first)
            return false;
    }
}

bool EpubStreamReader::Find(BookFileWindow& file, std::string_view name,
                            EpubEntry& entry) const noexcept
{
    std::array<std::uint8_t, 46> h{};
    for (auto pos = m_cd; m_end - pos >= h.size();)
    {
        if (!file.Read(pos, h) || read_little_endian_u32(h.data()) != 0x02014B50U)
            return false;
        const auto length = read_little_endian_u16(h.data() + 28);
        const auto step = 46U + length + read_little_endian_u16(h.data() + 30) +
                          read_little_endian_u16(h.data() + 32);
        if (step > m_end - pos)
            return false;
        std::array<std::uint8_t, 130> path{};
        if (length <= path.size() && file.Read(pos + 46, std::span{path}.first(length)) &&
            EpubZipExtractor::StripDotSlash({reinterpret_cast<const char*>(path.data()), length}) ==
                name)
        {
            entry.method = read_little_endian_u16(h.data() + 10);
            entry.crc = read_little_endian_u32(h.data() + 16);
            entry.compressed = read_little_endian_u32(h.data() + 20);
            entry.unpacked = read_little_endian_u32(h.data() + 24);
            const auto local = read_little_endian_u32(h.data() + 42);
            if ((h[8] & 1U) || local > m_cd || m_cd - local < 30U ||
                !file.Read(local, std::span{h}.first(30)) ||
                read_little_endian_u32(h.data()) != 0x04034B50U ||
                read_little_endian_u16(h.data() + 8) != entry.method)
                return false;
            const auto header =
                30U + read_little_endian_u16(h.data() + 26) + read_little_endian_u16(h.data() + 28);
            if (header > m_cd - local)
                return false;
            entry.offset = local + header;
            return entry.compressed <= m_cd - entry.offset;
        }
        pos += step;
    }
    return false;
}

namespace
{
struct EntryStream
{
    BookFileWindow& file;
    std::uint32_t cursor, end;
    void* context;
    EpubStreamReader::Sink sink;
    std::uint32_t crc{Crc32::kInitialSeed};

    static bool Read(void* ctx, std::uint8_t& byte) noexcept
    {
        auto& s = *static_cast<EntryStream*>(ctx);
        return s.cursor < s.end && s.file.Byte(s.cursor++, byte);
    }
    static bool Write(void* ctx, std::uint8_t byte) noexcept
    {
        auto& s = *static_cast<EntryStream*>(ctx);
        s.crc = Crc32::Update(s.crc, {&byte, 1});
        return s.sink(s.context, byte);
    }
};
} // namespace

Status EpubStreamReader::Extract(BookFileWindow& file, const EpubEntry& entry, void* ctx,
                                 Sink sink) noexcept
{
    EntryStream io{file, entry.offset, entry.offset + entry.compressed, ctx, sink};
    if (entry.method == 8)
    {
        auto n = EpubDeflate::InflateStream({{}, &io, EntryStream::Read},
                                            {m_history, entry.unpacked, &io, EntryStream::Write});
        if (!n)
            return n.error();
        if (*n != entry.unpacked)
            return StatusCode::MalformedPayload;
    }
    else if (entry.method == 0 && entry.compressed == entry.unpacked)
    {
        std::uint8_t value{};
        while (io.cursor < io.end)
            if (!EntryStream::Read(&io, value) || !EntryStream::Write(&io, value))
                return StatusCode::MalformedPayload;
    }
    else
        return StatusCode::NotSupported;
    if (!file.Error().is_ok())
        return file.Error();
    if (io.cursor != io.end || Crc32::Finalize(io.crc) != entry.crc)
        return StatusCode::ChecksumMismatch;
    return Status::ok();
}

Status EpubStreamReader::Stream(BookFileWindow& file, std::size_t index, void* ctx,
                                Sink sink) noexcept
{
    if (index >= m_count)
        return StatusCode::OutOfRange;
    return Extract(file, m_spine[index], ctx, sink);
}
} // namespace gbx::apps::book_reader
