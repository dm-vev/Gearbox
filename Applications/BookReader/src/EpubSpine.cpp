// Gearbox6 OS | BookReader | Resolve container and OPF tags across input boundaries.
#include "gbx/Applications/BookReader/EpubStreamReader.hpp"

namespace gbx::apps::book_reader
{
using foundation::Status;
using foundation::StatusCode;

static std::uint32_t IdKey(std::string_view id) noexcept
{
    return foundation::Crc32::Compute(
        {reinterpret_cast<const std::uint8_t*>(id.data()), id.size()});
}

bool EpubStreamReader::Tag(std::string_view tag) noexcept
{
    const auto name = tag.substr(0, tag.find_first_of(" \t\n\r/"));
    if (m_container)
    {
        if (name == "rootfile" && m_opfSize == 0)
        {
            auto path = EpubZipExtractor::ReadXmlAttr(tag, "full-path");
            if (path.empty() || path.size() > m_opf.size())
                return false;
            std::copy_n(path.data(), path.size(), m_opf.data());
            m_opfSize = path.size();
        }
        return true;
    }
    if (name == "spine" || tag.starts_with("/spine"))
    {
        m_inSpine = name == "spine";
        return true;
    }
    if (m_inSpine && name == "itemref")
    {
        auto id = EpubZipExtractor::ReadXmlAttr(tag, "idref");
        if (id.empty() || m_count == m_spine.size())
            return false;
        auto key = IdKey(id);
        for (std::size_t i = 0; i < m_items; ++i)
        {
            if (m_manifest[i].key == key)
            {
                m_spine[m_count++] = m_manifest[i].entry;
                return true;
            }
        }
        return false;
    }
    if (name != "item")
        return true;
    const auto type = EpubZipExtractor::ReadXmlAttr(tag, "media-type");
    if (!type.empty() && type != "application/xhtml+xml" && type != "text/html")
        return true;
    const auto id = EpubZipExtractor::ReadXmlAttr(tag, "id");
    auto href = EpubZipExtractor::ReadXmlAttr(tag, "href");
    std::array<char, 128> path{};
    const auto n = EpubZipExtractor::JoinRelativePath({m_opf.data(), m_opfSize},
                                                      href.substr(0, href.find('#')), path);
    if (!n || id.empty() || m_items == m_manifest.size())
        return false;
    auto& item = m_manifest[m_items];
    item.key = IdKey(id);
    for (std::size_t i = 0; i < m_items; ++i)
        if (m_manifest[i].key == item.key)
            return false;
    if (!Find(*m_file, {path.data(), n}, item.entry))
        return false;
    ++m_items;
    return true;
}

bool EpubStreamReader::Metadata(void* ctx, std::uint8_t byte) noexcept
{
    auto& s = *static_cast<EpubStreamReader*>(ctx);
    if (byte == '<')
    {
        s.m_inside = true;
        s.m_used = 0;
    }
    else if (s.m_inside && byte == '>')
    {
        s.m_inside = false;
        return s.Tag({s.m_tag.data(), s.m_used});
    }
    else if (s.m_inside)
    {
        if (s.m_used == s.m_tag.size())
            return false;
        s.m_tag[s.m_used++] = static_cast<char>(byte);
    }
    return true;
}

Status EpubStreamReader::Index(BookFileWindow& file) noexcept
{
    m_file = &file;
    m_count = m_items = m_opfSize = 0;
    m_container = true;
    m_inside = m_inSpine = false;
    EpubEntry entry{};
    if (!Directory(file) || !Find(file, "META-INF/container.xml", entry))
        return StatusCode::MalformedPayload;
    if (const auto st = Extract(file, entry, this, Metadata); !st.is_ok())
        return st;
    m_container = false;
    if (!m_opfSize || !Find(file, {m_opf.data(), m_opfSize}, entry))
        return StatusCode::MalformedPayload;
    if (const auto st = Extract(file, entry, this, Metadata); !st.is_ok())
        return st;
    if (!m_count)
        return StatusCode::MalformedPayload;
    return Status::ok();
}
} // namespace gbx::apps::book_reader
