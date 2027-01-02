// Gearbox6 OS | OfflineMaps | Range-based GPX input and recursive SD tile accounting.
#include "gbx/Applications/OfflineMaps/GpxTrackBrowser.hpp"
#include "gbx/Api/Navigation/GeoCoordinate.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::apps::offline_maps
{
using foundation::AsciiText;
using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;
using foundation::unexpected;
namespace
{
bool Suffix(std::string_view name, std::string_view suffix) noexcept
{
    return name.size() > suffix.size() &&
           AsciiText::EqualsIgnoreCase(name.substr(name.size() - suffix.size()), suffix);
}

[[nodiscard]] Expected<std::uint64_t> CountTiles(IMapStorage& storage, std::string_view dir,
                                                 unsigned depth) noexcept
{
    std::uint64_t cookie = 0, total = 0;
    MapFile entry;
    for (;;)
    {
        const auto prev = cookie;
        auto next = storage.Next(dir, cookie, entry);
        if (!next)
            return unexpected(next.error());
        if (!*next)
            return total;
        if (prev == cookie)
            return unexpected(Status{StatusCode::InputOutputError});
        const auto name = entry.name.view();
        if (name == "." || name == "..")
            continue;
        if (entry.directory)
        {
            foundation::StaticString<192> child{dir};
            if (depth >= 6 || name.find('/') != name.npos || !child.append_char('/') ||
                !child.append(name))
                return unexpected(Status{StatusCode::PathTooLong});
            auto bytes = CountTiles(storage, child.view(), depth + 1);
            if (!bytes)
                return unexpected(bytes.error());
            entry.size = *bytes;
        }
        else if (!Suffix(name, ".gbt"))
            continue;
        if (UINT64_MAX - total < entry.size)
            return unexpected(Status{StatusCode::OutOfRange});
        total += entry.size;
    }
}

std::string_view Attribute(std::string_view attrs, std::string_view key) noexcept
{
    while (!attrs.empty())
    {
        auto eq = attrs.find('=');
        if (eq == attrs.npos)
            break;
        auto name = AsciiText::TrimWhitespace(attrs.substr(0, eq));
        attrs = AsciiText::TrimWhitespace(attrs.substr(eq + 1));
        if (attrs.empty() || (attrs.front() != '"' && attrs.front() != '\''))
            break;
        auto close = attrs.find(attrs.front(), 1);
        if (close == attrs.npos)
            break;
        if (name == key)
            return attrs.substr(1, close - 1);
        attrs.remove_prefix(close + 1);
    }
    return {};
}

class TrackParser
{
public:
    explicit TrackParser(GpxTrack& track) noexcept
        : m_track(track)
    {
    }
    bool Feed(char ch) noexcept
    {
        if (!m_inside)
        {
            if (ch == '<')
            {
                m_inside = true;
                m_used = 0;
            }
            return true;
        }
        if (ch != '>')
        {
            if (m_used == m_tag.size())
                return false;
            m_tag[m_used++] = ch;
            return true;
        }
        m_inside = false;
        return Tag(AsciiText::TrimWhitespace({m_tag.data(), m_used}));
    }
    bool Complete() const noexcept { return !m_inside && m_closed && m_track.count >= 2; }

private:
    bool Tag(std::string_view tag) noexcept
    {
        if (tag.empty())
            return false;
        if (tag.front() == '?' || tag.front() == '!')
            return true;
        if (m_closed)
            return false;
        const auto closing = tag.front() == '/', single = tag.back() == '/';
        if (closing)
            tag.remove_prefix(1);
        if (single)
            tag.remove_suffix(1);
        auto name = tag.substr(0, tag.find_first_of(" \r\n\t"));
        auto attrs = tag.substr(name.size());
        auto key = foundation::Crc32::Compute(
            {reinterpret_cast<const std::uint8_t*>(name.data()), name.size()});
        if (closing)
        {
            if (single || !m_depth || m_stack[--m_depth] != key)
                return false;
            m_closed = m_depth == 0;
            return true;
        }
        name.remove_prefix(name.rfind(':') + 1);
        if ((!m_depth && name != "gpx") || m_depth == m_stack.size())
            return false;
        if (!single)
            m_stack[m_depth++] = key;
        if (name == "trkseg" || name == "rte" || name == "trk")
            m_segment = true;
        if (name != "trkpt" && name != "rtept")
            return true;
        std::int64_t lat{}, lon{};
        using api::navigation::GeoCoordinate;
        if (!GeoCoordinate::parse_fixed_decimal(Attribute(attrs, "lat"), 7, lat) ||
            !GeoCoordinate::parse_fixed_decimal(Attribute(attrs, "lon"), 7, lon) ||
            lat < -900000000 || lat > 900000000 || lon < -1800000000 || lon > 1800000000)
            return false;
        m_track.Add({static_cast<std::int32_t>(lat), static_cast<std::int32_t>(lon), m_segment});
        m_segment = false;
        return true;
    }
    GpxTrack& m_track;
    std::array<char, 768> m_tag{};
    std::array<std::uint32_t, 32> m_stack{};
    std::size_t m_used{}, m_depth{};
    bool m_inside{}, m_closed{}, m_segment{true};
};
} // namespace

Expected<std::uint64_t> TileCacheBytes(IMapStorage& storage) noexcept
{
    return CountTiles(storage, "/sd/maps/osm", 0);
}

void GpxTrack::Add(TrackPoint point) noexcept
{
    // Compact the entire sample, keeping the first and latest fixes and segment breaks.
    if (count == points.size())
    {
        for (std::size_t i = 1; i < count / 2; ++i)
        {
            points[i] = points[i * 2];
            points[i].segment |= points[i * 2 - 1].segment;
        }
        points[count / 2] = points.back();
        count = count / 2 + 1;
    }
    points[count++] = point;
    ++total;
}

void GpxTrack::Fit(MapTileViewer& viewer) const noexcept
{
    if (!count)
        return;
    auto low = points[0], high = low;
    for (const auto& p : std::span{points}.first(count))
    {
        low.lat = std::min(low.lat, p.lat);
        low.lon = std::min(low.lon, p.lon);
        high.lat = std::max(high.lat, p.lat);
        high.lon = std::max(high.lon, p.lon);
    }
    viewer.SetCenter(static_cast<std::int32_t>((std::int64_t{low.lat} + high.lat) / 2),
                     static_cast<std::int32_t>((std::int64_t{low.lon} + high.lon) / 2));
    viewer.SetZoom(MapTileViewer::kMaxZoom);
    while (viewer.GetZoom())
    {
        const auto a = viewer.LonLatToTile(low.lat, low.lon, viewer.GetZoom());
        const auto b = viewer.LonLatToTile(high.lat, high.lon, viewer.GetZoom());
        if (b.x * 256 + b.pixelX - (a.x * 256 + a.pixelX) <= 280 &&
            a.y * 256 + a.pixelY - (b.y * 256 + b.pixelY) <= 132)
            break;
        (void)viewer.ZoomOut();
    }
}

Status GpxTrackBrowser::Refresh(IMapStorage& storage) noexcept
{
    m_count = 0;
    std::uint64_t cookie = 0;
    MapFile entry{};
    for (;;)
    {
        const auto prev = cookie;
        const auto next = storage.Next(kDirectory, cookie, entry);
        if (!next)
            return next.error();
        if (!*next)
            return Status::ok();
        if (cookie == prev)
            return StatusCode::InputOutputError;
        auto name = entry.name.view();
        if (entry.directory || !Suffix(name, ".gpx") || name.find('/') != name.npos)
            continue;
        if (m_count == m_names.size())
            return StatusCode::QuotaExceeded;
        m_names[m_count++] = entry.name;
    }
}

Status GpxTrackBrowser::Load(IMapStorage& storage, std::size_t index, GpxTrack& target) noexcept
{
    if (index >= m_count)
        return StatusCode::OutOfRange;
    foundation::StaticString<160> path{kDirectory};
    if (!path.append_char('/') || !path.append(Name(index)))
        return StatusCode::PathTooLong;
    m_pending.count = m_pending.total = 0;
    TrackParser parser{m_pending};
    std::array<std::uint8_t, 1024> buf{};
    std::uint64_t offset = 0;
    for (;;)
    {
        const auto n = storage.ReadAt(path.view(), offset, buf);
        if (!n)
            return n.error();
        if (!*n)
            break;
        if (*n > buf.size())
            return StatusCode::InputOutputError;
        for (auto byte : std::span{buf}.first(*n))
            if (!parser.Feed(static_cast<char>(byte)))
                return StatusCode::MalformedPayload;
        offset += *n;
    }
    if (!parser.Complete())
        return StatusCode::MalformedPayload;
    m_pending.name = m_names[index];
    target = m_pending;
    return Status::ok();
}
} // namespace gbx::apps::offline_maps
