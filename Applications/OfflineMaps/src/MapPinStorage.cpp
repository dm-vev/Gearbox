// Gearbox6 OS | OfflineMaps | Strict versioned waypoint document, decoded before publication.
#include "gbx/Applications/OfflineMaps/MapStorage.hpp"
#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/Format.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::apps::offline_maps
{
using foundation::Status;
using foundation::StatusCode;

namespace
{
bool ValidName(std::string_view text) noexcept
{
    if (text.empty() || text.size() > 23)
        return false;
    while (!text.empty())
    {
        auto cp = foundation::utf8::decode_one(text);
        if (!cp.valid || cp.codepoint < 32)
            return false;
        text.remove_prefix(cp.byte_length);
    }
    return true;
}

class PinReader
{
public:
    explicit PinReader(std::string_view input) noexcept
        : m_text(input)
    {
    }
    bool Consume(std::string_view token) noexcept
    {
        m_text = foundation::AsciiText::TrimWhitespace(m_text);
        if (!m_text.starts_with(token))
            return false;
        m_text.remove_prefix(token.size());
        return true;
    }
    bool Number(std::int64_t& value) noexcept
    {
        m_text = foundation::AsciiText::TrimWhitespace(m_text);
        bool negative = m_text.starts_with('-');
        if (negative)
            m_text.remove_prefix(1);
        const auto digits = m_text.find_first_not_of("0123456789");
        if (!digits || digits > 10 || (digits > 1 && m_text.front() == '0'))
            return false;
        value = 0;
        for (char ch : m_text.substr(0, digits))
            value = value * 10 + (ch - '0');
        if (negative)
            value = -value;
        m_text.remove_prefix(digits);
        return true;
    }
    bool Name(foundation::StaticString<23>& out) noexcept
    {
        if (!Consume("\""))
            return false;
        out.clear();
        while (!m_text.empty())
        {
            auto ch = m_text.front();
            m_text.remove_prefix(1);
            if (ch == '"')
                return ValidName(out.view());
            if (ch == '\\')
            {
                if (m_text.empty())
                    return false;
                ch = m_text.front();
                m_text.remove_prefix(1);
                if (ch != '\\' && ch != '"' && ch != '/')
                    return false;
            }
            if (!out.append_char(ch))
                return false;
        }
        return false;
    }
    bool Pin(Waypoint& wp) noexcept
    {
        std::int64_t id{}, lat{}, lon{}, zoom{};
        if (!Consume("{") || !Consume("\"id\"") || !Consume(":") || !Number(id) || !Consume(",") ||
            !Consume("\"name\"") || !Consume(":") || !Name(wp.name) || !Consume(",") ||
            !Consume("\"latE7\"") || !Consume(":") || !Number(lat) || !Consume(",") ||
            !Consume("\"lonE7\"") || !Consume(":") || !Number(lon) || !Consume(",") ||
            !Consume("\"zoom\"") || !Consume(":") || !Number(zoom) || !Consume("}"))
            return false;
        if (id < 1 || id > UINT32_MAX || lat < -MapTileViewer::kMaxLatE7 ||
            lat > MapTileViewer::kMaxLatE7 || lon < -MapTileViewer::kMaxLonE7 ||
            lon >= MapTileViewer::kMaxLonE7 || zoom < 0 || zoom > MapTileViewer::kMaxZoom)
            return false;
        wp.id = static_cast<std::uint32_t>(id);
        wp.latE7 = static_cast<std::int32_t>(lat);
        wp.lonE7 = static_cast<std::int32_t>(lon);
        wp.zoom = static_cast<std::uint8_t>(zoom);
        return true;
    }
    bool Done() const noexcept { return foundation::AsciiText::TrimWhitespace(m_text).empty(); }

private:
    std::string_view m_text;
};
} // namespace

Status MapTileViewer::UpdateWaypoint(std::uint32_t id, std::string_view name, std::int32_t lat,
                                     std::int32_t lon, std::uint8_t zoom) noexcept
{
    if (!ValidName(name))
        return StatusCode::InvalidArgument;
    for (auto& pin : std::span{m_waypoints}.first(m_waypointCount))
    {
        if (pin.id != id)
            continue;
        (void)pin.name.assign(name);
        pin.latE7 = ClampLatitudeE7(lat);
        pin.lonE7 = WrapLongitudeE7(lon);
        pin.zoom = ClampZoom(zoom);
        return Status::ok();
    }
    return StatusCode::NotFound;
}

Status MapPinStorage::Load(IMapStorage& storage, MapTileViewer& viewer) noexcept
{
    std::size_t used = 0;
    auto bytes = std::span{reinterpret_cast<std::uint8_t*>(m_buffer.data()), m_buffer.size()};
    while (used < bytes.size())
    {
        const auto n = storage.ReadAt(kPath, used, bytes.subspan(used));
        if (!n)
        {
            if (used || n.error().code() != StatusCode::NotFound)
                return n.error();
            viewer.m_waypointCount = 0;
            viewer.m_nextWaypointId = 1;
            return Status::ok();
        }
        if (!*n)
            break;
        if (*n > bytes.size() - used)
            return StatusCode::InputOutputError;
        used += *n;
    }
    if (used == bytes.size())
        return StatusCode::BufferTooSmall;
    PinReader r{{m_buffer.data(), used}};
    std::int64_t next{};
    if (!r.Consume("{") || !r.Consume("\"version\"") || !r.Consume(":") || !r.Consume("1") ||
        !r.Consume(",") || !r.Consume("\"nextId\"") || !r.Consume(":") || !r.Number(next) ||
        next < 1 || next > UINT32_MAX || !r.Consume(",") || !r.Consume("\"pins\"") ||
        !r.Consume(":") || !r.Consume("["))
        return StatusCode::MalformedPayload;
    std::size_t count = 0;
    while (!r.Consume("]"))
    {
        if (count == m_pending.size() || (count && !r.Consume(",")) || !r.Pin(m_pending[count]) ||
            m_pending[count].id >= next)
            return StatusCode::MalformedPayload;
        for (std::size_t j = 0; j < count; ++j)
            if (m_pending[j].id == m_pending[count].id)
                return StatusCode::MalformedPayload;
        ++count;
    }
    if (!r.Consume("}") || !r.Done())
        return StatusCode::MalformedPayload;
    std::copy_n(m_pending.data(), count, viewer.m_waypoints.data());
    viewer.m_waypointCount = count;
    viewer.m_nextWaypointId = static_cast<std::uint32_t>(next);
    return Status::ok();
}

Status MapPinStorage::Save(IMapStorage& storage, const MapTileViewer& viewer) noexcept
{
    foundation::BufferWriter w{m_buffer};
    w.write("{\"version\":1,\"nextId\":").write_u64(viewer.m_nextWaypointId).write(",\"pins\":[");
    for (std::size_t i = 0; i < viewer.m_waypointCount; ++i)
    {
        const auto& pin = viewer.m_waypoints[i];
        if (!ValidName(pin.name.view()))
            return StatusCode::InvalidArgument;
        if (i)
            w.write(",");
        w.write("{\"id\":").write_u64(pin.id).write(",\"name\":\"");
        for (const auto ch : pin.name.view())
        {
            if (ch == '\\' || ch == '"')
                w.write_char('\\');
            w.write_char(ch);
        }
        w.write("\",\"latE7\":")
            .write_i64(pin.latE7)
            .write(",\"lonE7\":")
            .write_i64(pin.lonE7)
            .write(",\"zoom\":")
            .write_u64(pin.zoom)
            .write("}");
    }
    w.write("]}");
    if (w.truncated())
        return StatusCode::BufferTooSmall;
    return storage.WriteFile(kPath,
                             {reinterpret_cast<const std::uint8_t*>(m_buffer.data()), w.size()});
}
} // namespace gbx::apps::offline_maps
