// System image — translate SDK frames into owner-scoped VFS operations.
#include "TDeckStorageClock.hpp"
#include "TDeckWorld1.hpp"
#include "gbx/Api/Storage/DirectoryEntry.hpp"
#include "gbx/Api/Storage/OpenOptions.hpp"
#include "gbx/Api/System/SystemRuntimeHooks.hpp"
#include "gbx/Foundation/ScatterBuffer.hpp"
#include <limits>

namespace gbx::system_image
{
namespace
{
using foundation::Status;
using foundation::StatusCode;
namespace storage = api::storage;
using Router = kernel::virtual_file_system::VfsRouter;

std::string_view PathAt(const World1Session& s, std::uintptr_t address) noexcept
{
    const auto* p = s.Buffer<storage::Path>(address);
    if (!p || p->size_bytes() > storage::Path::kMaxPathBytes || !p->is_absolute())
        return {};
    return p->view();
}
Status Stat(Router& router, World1Session& s, std::string_view path, std::uintptr_t target) noexcept
{
    auto* attrs = s.Buffer<storage::FileAttributes>(target);
    if (!attrs)
        return StatusCode::InvalidVirtualAddress;
    auto r = router.Stat(path, s.identity);
    if (!r)
        return r.error();
    *attrs = {};
    attrs->size_bytes = r->sizeBytes;
    attrs->kind = static_cast<storage::NodeKind>(r->type);
    attrs->permissions = storage::PermissionMask{r->permissions};
    return {};
}
Status ReadDirectory(Router& router, World1Session& s, World1Object& file, const World1Frame& f,
                     std::uintptr_t* low) noexcept
{
    auto* out = s.Buffer<storage::DirectoryEntry>(f.arg3, f.arg4);
    auto* meta = s.Buffer<api::system::DirectoryBatchSyscallOut>(f.arg5);
    if (!low || !meta || !out || !f.arg4)
        return StatusCode::InvalidArgument;
    auto cookie = api::system::JoinU64(f.arg1, f.arg2);
    *low = 0;
    *meta = {cookie, false};
    while (*low < f.arg4)
    {
        GbxDirectoryEntry e{};
        auto r = router.ReadDir(file.path.view(), cookie, e, s.identity);
        if (!r)
            return r.error();
        if (!*r)
        {
            meta->reachedEnd = true;
            break;
        }
        if (e.name_length > storage::DirectoryEntry::kMaxEntryNameBytes || cookie == e.next_cookie)
            return StatusCode::MalformedPayload;
        cookie = e.next_cookie;
        out[(*low)++] = storage::DirectoryEntry{{e.name, e.name_length},
                                                static_cast<storage::NodeKind>(e.type),
                                                e.size_bytes,
                                                e.modified_wall_ns,
                                                {},
                                                {},
                                                {},
                                                cookie};
        meta->nextCookie = cookie;
    }
    return {};
}
Status Seek(Router& router, World1Session& s, World1Object& file, const World1Frame& f,
            std::uintptr_t* low, std::uintptr_t* high) noexcept
{
    if (!low || !high)
        return StatusCode::InvalidArgument;
    std::uint64_t start = 0;
    if (f.flags == GBX_SEEK_FROM_CURRENT)
        start = file.cursor;
    else if (f.flags == GBX_SEEK_FROM_END)
    {
        const auto info = router.Stat(file.path.view(), s.identity);
        if (!info)
            return info.error();
        start = info->sizeBytes;
    }
    else if (f.flags != GBX_SEEK_FROM_START)
        return StatusCode::NotSupported;
    const auto delta = api::system::JoinU64(f.arg1, f.arg2);
    if ((delta > INT64_MAX && 0ULL - delta > start) ||
        (delta <= INT64_MAX && start > UINT64_MAX - delta))
        return StatusCode::OutOfRange;
    file.cursor = start + delta;
    *low = api::system::Lo32(file.cursor);
    *high = api::system::Hi32(file.cursor);
    return {};
}
template <bool Write>
Status Transfer(Router& router, World1Session& s, World1Object& file, const World1Frame& f,
                std::uintptr_t* low) noexcept
{
    using Segment =
        std::conditional_t<Write, foundation::ConstScatterBuffer, foundation::ScatterBuffer>;
    if (!low || f.flags > 2U)
        return StatusCode::InvalidArgument;
    *low = 0;
    const bool vectored = f.flags == 2;
    const Segment* segments = vectored ? s.Buffer<Segment>(f.arg1, f.arg2) : nullptr;
    if (vectored && (!segments || f.arg2 > 64U))
        return StatusCode::InvalidArgument;
    auto pos = f.flags == 1 ? api::system::JoinU64(f.arg3, f.arg4) : file.cursor;
    for (std::size_t i = 0; i < (vectored ? f.arg2 : 1U); ++i)
    {
        const auto size = vectored ? segments[i].length : f.arg2;
        if (!size)
            continue;
        const auto ptr = vectored ? reinterpret_cast<std::uintptr_t>(segments[i].data) : f.arg1;
        auto* p = s.Buffer<std::uint8_t>(ptr, size);
        if (!p || size > UINT64_MAX - pos || size > SIZE_MAX - *low)
            return *low ? Status{} : Status{StatusCode::InvalidArgument};
        const auto n = Write ? router.Write(file.fd, file.owner, pos, {p, size})
                             : router.Read(file.fd, file.owner, pos, {p, size});
        if (!n)
            return *low ? Status{} : n.error();
        *low += *n;
        pos += *n;
        if (f.flags != 1)
            file.cursor = pos;
        if (*n < size)
            break;
    }
    return {};
}

Status PathOperation(Router& router, World1Session& s, const World1Frame& f) noexcept
{
    const auto path = PathAt(s, f.arg0);
    if (path.empty())
        return StatusCode::InvalidArgument;
    switch (f.syscall_number)
    {
    case GBX_SYSCALL_VFS_STAT:
        return Stat(router, s, path, f.arg1);
    case GBX_SYSCALL_VFS_SYNC:
        return router.SyncMount(path, s.identity);
    case GBX_SYSCALL_VFS_UNLINK:
        return router.Unlink(path, s.identity);
    case GBX_SYSCALL_VFS_CREATE_DIRECTORY:
        return router.Mkdir(path, s.identity);
    case GBX_SYSCALL_VFS_RENAME:
    {
        const auto dst = PathAt(s, f.arg1);
        return dst.empty() ? Status{StatusCode::InvalidArgument}
                           : router.Rename(path, dst, s.identity);
    }
    default:
        return StatusCode::NotSupported;
    }
}
} // namespace

Status TDeckWorld1::Open(World1Session& s, const World1Frame& f, std::uintptr_t* low) noexcept
{
    const auto path = PathAt(s, f.arg0);
    if (!low || path.empty())
        return StatusCode::InvalidArgument;
    auto& router = m_clock.Vfs();
    auto ref = Create(s, GBX_OBJ_OPEN_FILE);
    if (!ref)
        return StatusCode::HandleTableExhausted;
    auto& obj = static_cast<World1Object&>(*ref);
    if (!obj.path.assign(path))
        return StatusCode::PathTooLong;
    auto rights = GBX_RIGHT_INSPECT | GBX_RIGHT_DUPLICATE;
    if (f.flags == 2U)
    {
        auto stat = router.Stat(path, s.identity);
        if (!stat)
            return stat.error();
        if (stat->type != GBX_NODE_DIRECTORY)
            return StatusCode::NotDirectory;
        rights |= GBX_RIGHT_READ;
    }
    else if (!f.flags)
    {
        const auto* opt = s.Buffer<storage::OpenOptions>(f.arg1);
        if (!opt)
            return StatusCode::InvalidArgument;
        const auto options = *opt;
        if (auto st = options.validate(); !st)
            return st;
        if (options.flag_set().has(storage::OpenFlag::Execute))
            return StatusCode::NotSupported;
        if (options.has_write() && !(s.identity.capabilities.mask & GBX_CAP_VFS_WRITE))
            return StatusCode::CapabilityMissing;
        auto fd = router.Open(path, options.flag_set().bits(), s.identity);
        if (!fd)
            return fd.error();
        obj.router = &router;
        obj.fd = *fd;
        if (options.has_read())
            rights |= GBX_RIGHT_READ;
        if (options.has_write())
            rights |= GBX_RIGHT_WRITE;
    }
    else
        return StatusCode::NotSupported;
    auto handle = s.handles.insert(std::move(ref), rights);
    if (!handle)
        return handle.error();
    *low = *handle;
    return {};
}
Status TDeckWorld1::Files(World1Session& s, const World1Frame& f, std::uintptr_t* low,
                          std::uintptr_t* high) noexcept
{
    auto& router = m_clock.Vfs();
    const auto op = f.syscall_number;
    if (op == GBX_SYSCALL_VFS_OPEN)
        return Open(s, f, low);
    if ((op == GBX_SYSCALL_VFS_STAT && f.flags < 2U) ||
        (op == GBX_SYSCALL_VFS_SYNC && (f.flags == 4 || f.flags == 5)) ||
        op == GBX_SYSCALL_VFS_UNLINK || op == GBX_SYSCALL_VFS_RENAME ||
        op == GBX_SYSCALL_VFS_CREATE_DIRECTORY)
        return PathOperation(router, s, f);
    const auto rights = op == GBX_SYSCALL_VFS_WRITEV ? GBX_RIGHT_WRITE
                        : (op == GBX_SYSCALL_VFS_READV || op == GBX_SYSCALL_VFS_READ_DIRECTORY)
                            ? GBX_RIGHT_READ
                            : GBX_RIGHT_INSPECT;
    if (f.arg0 > UINT32_MAX)
        return StatusCode::InvalidHandle;
    auto handle = s.handles.lookup(static_cast<GbxHandle>(f.arg0), GBX_OBJ_OPEN_FILE, rights);
    if (!handle)
        return handle.error();
    auto& obj = static_cast<World1Object&>(*handle->object);
    if (op == GBX_SYSCALL_VFS_STAT && f.flags == 2)
        return Stat(router, s, obj.path.view(), f.arg1);
    if (op == GBX_SYSCALL_VFS_READ_DIRECTORY)
        return obj.fd ? Status{StatusCode::NotDirectory} : ReadDirectory(router, s, obj, f, low);
    if (!obj.fd)
        return StatusCode::IsDirectory;
    switch (op)
    {
    case GBX_SYSCALL_VFS_READV:
        return Transfer<false>(router, s, obj, f, low);
    case GBX_SYSCALL_VFS_WRITEV:
        return Transfer<true>(router, s, obj, f, low);
    case GBX_SYSCALL_VFS_SYNC:
        return router.Sync(obj.fd, obj.owner);
    case GBX_SYSCALL_VFS_SEEK:
        return Seek(router, s, obj, f, low, high);
    default:
        return StatusCode::NotSupported;
    }
}
} // namespace gbx::system_image
