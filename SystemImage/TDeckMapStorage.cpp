// Gearbox6 OS | T-Deck | Cookie-based SD enumeration and decimal GPX output.
#include "TDeckMapStorage.hpp"
#include "TDeckShellBridge.hpp"
#include "gbx/Applications/OfflineMaps/GpxTrackBrowser.hpp"
#include "gbx/Foundation/Format.hpp"

namespace gbx::system_image
{
using apps::offline_maps::GpxTrackBrowser;
using foundation::Expected;
using foundation::Status;
using foundation::StatusCode;
using foundation::unexpected;
using kernel::virtual_file_system::kInvalidVfsDescriptor;

Expected<bool> TDeckMapStorage::Next(std::string_view dir, std::uint64_t& cookie,
                                     apps::offline_maps::MapFile& out) noexcept
{
    if (!dir.starts_with("/sd/maps/") || dir.find("/../") != dir.npos)
        return unexpected(Status{StatusCode::AccessDenied});
    GbxDirectoryEntry entry{};
    for (;;)
    {
        auto next =
            m_clock.Vfs().ReadDir(dir, cookie, entry, VfsStorageFileAdapter::SystemCaller());
        if (!next || !*next)
            return next;
        if (cookie == entry.next_cookie)
            return unexpected(Status{StatusCode::InputOutputError});
        cookie = entry.next_cookie;
        if (entry.type != GBX_NODE_DIRECTORY && entry.type != GBX_NODE_REGULAR_FILE)
            continue;
        if (!out.name.assign({entry.name, entry.name_length}))
            return unexpected(Status{StatusCode::PathTooLong});
        out.directory = entry.type == GBX_NODE_DIRECTORY;
        out.size = entry.size_bytes;
        return true;
    }
}

Expected<std::size_t> TDeckMapStorage::ReadAt(std::string_view path, std::uint64_t offset,
                                              std::span<std::uint8_t> out) noexcept
{
    if (path != apps::offline_maps::MapPinStorage::kPath &&
        (!path.starts_with("/sd/maps/gpx/") || path.find("/../") != path.npos))
        return unexpected(Status{StatusCode::AccessDenied});
    const auto caller = VfsStorageFileAdapter::SystemCaller();
    const auto fd = m_clock.Vfs().Open(path, GBX_OPEN_READ, caller);
    if (!fd)
        return unexpected(fd.error());
    const auto result = m_clock.Vfs().Read(*fd, caller.processId, offset, out);
    (void)m_clock.Vfs().Close(*fd, caller.processId);
    return result;
}

Status TDeckMapStorage::WriteFile(std::string_view path,
                                  std::span<const std::uint8_t> data) noexcept
{
    if (path != apps::offline_maps::MapPinStorage::kPath)
        return StatusCode::AccessDenied;
    return detail::WriteVfsFileHelper(m_clock, path, data);
}

Status TDeckMapStorage::BeginTrack(std::string_view name) noexcept
{
    if (m_fd != kInvalidVfsDescriptor)
        return StatusCode::Busy;
    if (name.empty() || name.find_first_of("/\\") != name.npos)
        return StatusCode::InvalidArgument;
    const auto caller = VfsStorageFileAdapter::SystemCaller();
    for (auto dir : {std::string_view{"/sd/maps"}, GpxTrackBrowser::kDirectory})
    {
        auto st = m_clock.Vfs().Mkdir(dir, caller);
        if (!st.is_ok() && st.code() != StatusCode::AlreadyExists)
            return st;
    }
    for (unsigned i = 0; i < 10000; ++i)
    {
        std::array<char, 128> path{};
        foundation::BufferWriter w{path};
        w.write(GpxTrackBrowser::kDirectory).write("/").write(name);
        if (i)
            w.write("-").write_u64(i);
        w.write(".gpx");
        if (w.truncated())
            return StatusCode::PathTooLong;
        auto exists = m_clock.Vfs().Stat(w.view(), caller);
        if (exists)
            continue;
        if (exists.error().code() != StatusCode::NotFound)
            return exists.error();
        auto fd = m_clock.Vfs().Open(w.view(),
                                     GBX_OPEN_WRITE | GBX_OPEN_CREATE | GBX_OPEN_EXCLUSIVE, caller);
        if (!fd)
            return fd.error();
        m_fd = *fd;
        m_offset = 0;
        const auto st = AppendRaw("<gpx version=\"1.1\" creator=\"Gearbox6\" "
                                  "xmlns=\"http://www.topografix.com/GPX/1/1\"><trk><trkseg>\n");
        if (!st.is_ok())
        {
            (void)m_clock.Vfs().Close(m_fd, caller.processId);
            m_fd = kInvalidVfsDescriptor;
        }
        return st;
    }
    return StatusCode::QuotaExceeded;
}

static void WriteDegrees(foundation::BufferWriter& w, std::int32_t e7) noexcept
{
    if (e7 < 0)
        w.write("-");
    const auto mag = static_cast<std::uint32_t>(e7 < 0 ? -std::int64_t{e7} : e7);
    w.write_u64(mag / 10000000U).write(".");
    for (std::uint32_t place = 1000000U; place; place /= 10U)
        w.write_u64((mag / place) % 10);
}

Status TDeckMapStorage::AppendTrackPoint(const apps::offline_maps::GpsFix& fix) noexcept
{
    std::array<char, 96> text{};
    foundation::BufferWriter w{text};
    w.write("<trkpt lat=\"");
    WriteDegrees(w, fix.latE7);
    w.write("\" lon=\"");
    WriteDegrees(w, fix.lonE7);
    return AppendRaw(w.write("\"/>\n").view());
}

Status TDeckMapStorage::AppendRaw(std::string_view text) noexcept
{
    if (m_fd == kInvalidVfsDescriptor)
        return StatusCode::InvalidState;
    auto bytes = std::span{reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
    while (!bytes.empty())
    {
        const auto n = m_clock.Vfs().Write(m_fd, VfsStorageFileAdapter::SystemCaller().processId,
                                           m_offset, bytes);
        if (!n)
            return n.error();
        if (!*n || *n > bytes.size())
            return StatusCode::InputOutputError;
        bytes = bytes.subspan(*n);
        m_offset += *n;
    }
    return Status::ok();
}

Status TDeckMapStorage::EndTrack() noexcept
{
    if (m_fd == kInvalidVfsDescriptor)
        return Status::ok();
    auto st = AppendRaw("</trkseg></trk></gpx>\n");
    const auto pid = VfsStorageFileAdapter::SystemCaller().processId;
    if (st.is_ok())
        st = m_clock.Vfs().Sync(m_fd, pid);
    auto closed = m_clock.Vfs().Close(m_fd, pid);
    m_fd = kInvalidVfsDescriptor;
    return st.is_ok() ? closed : st;
}
} // namespace gbx::system_image
