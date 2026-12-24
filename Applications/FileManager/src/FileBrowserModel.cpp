#include "gbx/Applications/FileManager/FileBrowserModel.hpp"

#include <algorithm>

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/PathView.hpp"

namespace gbx::apps::file_manager
{
namespace
{
using namespace gbx::foundation;

struct SeedEntry
{
    std::string_view path;
    FileKind kind;
    std::uint32_t sizeBytes;
};

constexpr std::array<std::string_view, 5U> kRoots = {"/sd", "/flash", "/dev", "/sys", "/srv"};
constexpr std::array<SeedEntry, 11U> kSeeds = {{
    {"/sd/apps", FileKind::Directory, 0U},
    {"/sd/notes", FileKind::Directory, 0U},
    {"/sd/books", FileKind::Directory, 0U},
    {"/sd/README.md", FileKind::RegularFile, 1280U},
    {"/sd/notes/todo.md", FileKind::RegularFile, 256U},
    {"/sd/apps/launcher.gbx", FileKind::RegularFile, 49152U},
    {"/flash/kernel.bin", FileKind::RegularFile, 524288U},
    {"/dev/lora0", FileKind::Device, 0U},
    {"/dev/gps0", FileKind::Device, 0U},
    {"/sys/version", FileKind::RegularFile, 64U},
    {"/srv/meshd", FileKind::Device, 0U},
}};

[[nodiscard]] bool IsRootMount(std::string_view p) noexcept
{
    return std::find(kRoots.begin(), kRoots.end(), p) != kRoots.end();
}
[[nodiscard]] bool IsReadOnly(std::string_view p) noexcept
{
    const PathView pv{p};
    return pv.is_root() || pv.is_within_lexical_prefix(PathView{"/flash"}) ||
           pv.is_within_lexical_prefix(PathView{"/dev"}) ||
           pv.is_within_lexical_prefix(PathView{"/sys"});
}
[[nodiscard]] bool IsSameOrChild(std::string_view parent, std::string_view target) noexcept
{
    return target == parent || (target.starts_with(parent) && target.size() > parent.size() &&
                                target[parent.size()] == '/');
}
[[nodiscard]] Status ValidatePath(std::string_view raw,
                                  StaticString<FileBrowserModel::kMaxPathBytes>& out) noexcept
{
    const PathView pv{raw};
    if (raw.empty() || !pv.is_absolute() || raw.size() > FileBrowserModel::kMaxPathBytes ||
        raw.find("//") != std::string_view::npos)
        return Status{StatusCode::InvalidArgument};
    if (pv.has_invalid_characters() || pv.has_dot_segments())
        return Status{StatusCode::AccessDenied};
    std::string_view t = raw;
    while (t.size() > 1U && t.back() == '/')
        t.remove_suffix(1U);
    const bool ok =
        (t == "/") || std::any_of(kRoots.begin(), kRoots.end(), [t](std::string_view r)
                                  { return PathView{t}.is_within_lexical_prefix(PathView{r}); });
    if (!ok)
        return Status{StatusCode::NotFound};
    return out.assign(t) ? Status::ok() : Status{StatusCode::PathTooLong};
}
[[nodiscard]] int CmpNoCase(std::string_view a, std::string_view b) noexcept
{
    const std::size_t n = std::min(a.size(), b.size());
    for (std::size_t i = 0U; i < n; ++i)
    {
        const char ca = AsciiText::ToLower(a[i]);
        const char cb = AsciiText::ToLower(b[i]);
        if (ca != cb)
            return (ca < cb) ? -1 : 1;
    }
    return (a.size() == b.size()) ? 0 : ((a.size() < b.size()) ? -1 : 1);
}
[[nodiscard]] bool ComesBefore(const FileEntry& a, const FileEntry& b, SortMode mode) noexcept
{
    const bool da = (a.kind == FileKind::Directory);
    const bool db = (b.kind == FileKind::Directory);
    if (mode != SortMode::KindAsc && da != db)
        return da;
    if (mode == SortMode::NameDesc)
        return CmpNoCase(a.name.view(), b.name.view()) > 0;
    if (mode == SortMode::SizeDesc && a.sizeBytes != b.sizeBytes)
        return a.sizeBytes > b.sizeBytes;
    if (mode == SortMode::KindAsc && a.kind != b.kind)
        return static_cast<std::uint8_t>(a.kind) < static_cast<std::uint8_t>(b.kind);
    return CmpNoCase(a.name.view(), b.name.view()) < 0;
}
} // namespace

FileBrowserModel::FileBrowserModel() noexcept
{
    for (auto r : kRoots)
        AddEntry(r, FileKind::Directory, 0U);
    for (const auto& s : kSeeds)
        AddEntry(s.path, s.kind, s.sizeBytes);
    (void)m_currentPath.assign("/sd");
    RebuildVisible();
}
Status FileBrowserModel::NavigateTo(std::string_view path) noexcept
{
    StaticString<kMaxPathBytes> norm{};
    if (const Status st = ValidatePath(path, norm); !st.is_ok())
        return st;
    if (norm.view() != "/")
    {
        const std::int32_t idx = FindEntryIndex(norm.view());
        if (idx < 0 || m_entries[static_cast<std::size_t>(idx)].kind != FileKind::Directory)
            return Status{(idx < 0) ? StatusCode::NotFound : StatusCode::NotDirectory};
    }
    m_currentPath = norm;
    RebuildVisible();
    return Status::ok();
}
std::size_t FileBrowserModel::FormatBreadcrumbs(std::span<char> dst) const noexcept
{
    if (dst.empty())
        return 0U;
    StaticString<kMaxPathBytes * 2U> built{"/"};
    for (const std::string_view seg : PathView{m_currentPath.view()})
        if (!built.append(" > ") || !built.append(seg))
            break;
    const std::size_t len = std::min(built.size(), dst.size() - 1U);
    std::copy_n(built.view().data(), len, dst.data());
    dst[len] = '\0';
    return len;
}
Status FileBrowserModel::ToggleSelection(std::string_view entryPath) noexcept
{
    StaticString<kMaxPathBytes> norm{};
    if (const Status st = ValidatePath(entryPath, norm); !st.is_ok())
        return st;
    const std::int32_t idx = FindEntryIndex(norm.view());
    if (idx < 0)
        return Status{StatusCode::NotFound};
    bool& sel = m_entries[static_cast<std::size_t>(idx)].selected;
    sel = !sel;
    return Status::ok();
}
Status FileBrowserModel::StageClipboard(std::string_view src, ClipboardOp op,
                                        bool requireWritable) noexcept
{
    StaticString<kMaxPathBytes> norm{};
    if (const Status st = ValidatePath(src, norm); !st.is_ok())
        return st;
    if (requireWritable && (IsReadOnly(norm.view()) || IsRootMount(norm.view())))
        return Status{StatusCode::ReadOnlyFileSystem};
    if (FindEntryIndex(norm.view()) < 0)
        return Status{StatusCode::NotFound};
    m_clipboardPath = norm;
    m_clipboardOp = op;
    return Status::ok();
}
Status FileBrowserModel::PasteIntoCurrent() noexcept
{
    if (m_clipboardOp == ClipboardOp::None)
        return Status{StatusCode::InvalidState};
    if (IsReadOnly(m_currentPath.view()))
        return Status{StatusCode::ReadOnlyFileSystem};
    const std::string_view src = m_clipboardPath.view();
    if (FindEntryIndex(src) < 0)
        return Status{StatusCode::NotFound};
    StaticString<kMaxPathBytes> target{};
    if (const Status st =
            join_single_path_component(m_currentPath.view(), PathView{src}.file_name(), target);
        !st.is_ok())
        return st;
    if (IsSameOrChild(src, target.view()) || FindEntryIndex(target.view()) >= 0)
        return Status{IsSameOrChild(src, target.view()) ? StatusCode::InvalidArgument
                                                        : StatusCode::AlreadyExists};
    if (const Status st = CopySubtree(src, target.view()); !st.is_ok())
        return st;
    if (m_clipboardOp == ClipboardOp::Move)
    {
        RemoveRangeByPrefix(src);
        m_clipboardOp = ClipboardOp::None;
        m_clipboardPath.clear();
    }
    RebuildVisible();
    return Status::ok();
}
Status FileBrowserModel::DeleteEntry(std::string_view entryPath) noexcept
{
    StaticString<kMaxPathBytes> norm{};
    if (const Status st = ValidatePath(entryPath, norm); !st.is_ok())
        return st;
    if (IsReadOnly(norm.view()) || IsRootMount(norm.view()))
        return Status{StatusCode::ReadOnlyFileSystem};
    if (FindEntryIndex(norm.view()) < 0)
        return Status{StatusCode::NotFound};
    RemoveRangeByPrefix(norm.view());
    if (IsSameOrChild(norm.view(), m_clipboardPath.view()))
    {
        m_clipboardOp = ClipboardOp::None;
        m_clipboardPath.clear();
    }
    if (IsSameOrChild(norm.view(), m_currentPath.view()))
        (void)m_currentPath.assign(PathView{norm.view()}.parent_path().view());
    RebuildVisible();
    return Status::ok();
}
Status FileBrowserModel::CreateDirectory(std::string_view name) noexcept
{
    if (IsReadOnly(m_currentPath.view()))
        return Status{StatusCode::ReadOnlyFileSystem};
    StaticString<kMaxPathBytes> full{};
    if (name.size() > kMaxNameBytes ||
        !join_single_path_component(m_currentPath.view(), name, full).is_ok())
        return Status{StatusCode::InvalidArgument};
    if (FindEntryIndex(full.view()) >= 0 || m_entryCount >= kMaxEntries)
        return Status{(m_entryCount >= kMaxEntries) ? StatusCode::NoSpaceLeft
                                                    : StatusCode::AlreadyExists};
    AddEntry(full.view(), FileKind::Directory, 0U);
    RebuildVisible();
    return Status::ok();
}
Expected<std::size_t> FileBrowserModel::SaveCheckpoint(std::span<std::uint8_t> dst) const noexcept
{
    std::array<std::uint8_t, kMaxPayloadBytes> payload{};
    BinaryWriter w{payload};
    bool ok = w.WriteLengthPrefixedString(m_currentPath.view()).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(m_sortMode)).is_ok() &&
              w.WriteU8(static_cast<std::uint8_t>(m_clipboardOp)).is_ok() &&
              w.WriteLengthPrefixedString(m_clipboardPath.view()).is_ok() &&
              w.WriteU16(static_cast<std::uint16_t>(SelectedCount())).is_ok();
    for (std::size_t i = 0U; i < m_entryCount && ok; ++i)
        if (m_entries[i].selected)
            ok = w.WriteLengthPrefixedString(m_entries[i].path.view()).is_ok();
    if (!ok)
        return unexpected(w.GetStatus());
    return CheckpointEnvelope::Seal(kCheckpointMagic, kCheckpointSchemaVersion, w.WrittenSpan(),
                                    dst);
}
Status FileBrowserModel::RestoreCheckpoint(std::span<const std::uint8_t> env) noexcept
{
    const auto p = CheckpointEnvelope::Verify(kCheckpointMagic, kCheckpointSchemaVersion, env);
    if (!p.has_value())
        return p.error();
    BinaryReader r{p.value()};
    const auto cur = r.ReadLengthPrefixedString();
    const auto sort = r.ReadU8();
    const auto clipOp = r.ReadU8();
    const auto clip = r.ReadLengthPrefixedString();
    const auto selN = r.ReadU16();
    if (!cur || !sort || !clipOp || !clip || !selN)
        return Status{StatusCode::CheckpointCorrupt};
    StaticString<kMaxPathBytes> nextPath{}, nextClip{};
    if (!ValidatePath(cur.value(), nextPath).is_ok() || sort.value() > 3U || clipOp.value() > 2U ||
        selN.value() > kMaxEntries ||
        (clipOp.value() != 0U && !ValidatePath(clip.value(), nextClip).is_ok()))
        return Status{StatusCode::MalformedPayload};
    std::array<std::int32_t, kMaxEntries> selIdx{};
    for (std::uint16_t i = 0U; i < selN.value(); ++i)
    {
        const auto sp = r.ReadLengthPrefixedString();
        if (!sp.has_value())
            return Status{StatusCode::CheckpointCorrupt};
        selIdx[i] = FindEntryIndex(sp.value());
    }
    if (!r.IsAtEnd())
        return Status{StatusCode::CheckpointCorrupt};
    m_currentPath = nextPath;
    m_sortMode = static_cast<SortMode>(sort.value());
    m_clipboardOp = static_cast<ClipboardOp>(clipOp.value());
    m_clipboardPath = nextClip;
    ClearSelection();
    for (std::uint16_t i = 0U; i < selN.value(); ++i)
        if (selIdx[i] >= 0)
            m_entries[static_cast<std::size_t>(selIdx[i])].selected = true;
    RebuildVisible();
    return Status::ok();
}
void FileBrowserModel::RebuildVisible() noexcept
{
    m_visibleCount = 0U;
    for (std::size_t i = 0U; i < m_entryCount; ++i)
    {
        if (m_entries[i].path.view() == "/" ||
            PathView{m_entries[i].path.view()}.parent_path().view() != m_currentPath.view())
            continue;
        std::size_t pos = m_visibleCount++;
        while (pos > 0U &&
               ComesBefore(m_entries[i], m_entries[m_visibleIndices[pos - 1U]], m_sortMode))
            m_visibleIndices[pos] = m_visibleIndices[pos - 1U], --pos;
        m_visibleIndices[pos] = i;
    }
}
Status FileBrowserModel::CopySubtree(std::string_view src, std::string_view dst) noexcept
{
    const std::size_t snap = m_entryCount;
    std::size_t need = 0U;
    for (std::size_t i = 0U; i < snap; ++i)
        need += IsSameOrChild(src, m_entries[i].path.view()) ? 1U : 0U;
    if (need > (kMaxEntries - m_entryCount))
        return Status{StatusCode::NoSpaceLeft};
    for (std::size_t i = 0U; i < snap; ++i)
    {
        const std::string_view ep = m_entries[i].path.view();
        if (!IsSameOrChild(src, ep))
        {
            continue;
        }
        StaticString<kMaxPathBytes> target{};
        if (!target.assign(dst) || !target.append(ep.substr(src.size())))
        {
            m_entryCount = snap;
            return Status{StatusCode::PathTooLong};
        }
        AddEntry(target.view(), m_entries[i].kind, m_entries[i].sizeBytes);
    }
    return Status::ok();
}
} // namespace gbx::apps::file_manager
