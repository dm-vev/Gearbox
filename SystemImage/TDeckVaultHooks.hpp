// Layer: System Image | PSRAM-resident vault hooks
#pragma once
#include "TDeckShellBridge.hpp"
#include "gbx/Applications/SecurityVault/VaultStore.hpp"
#include <algorithm>

namespace gbx::system_image::detail
{
[[nodiscard]] inline foundation::Expected<std::size_t>
ReadVaultFile(void* raw, std::string_view path, std::span<std::uint8_t> out) noexcept
{
    auto& sc = *static_cast<TDeckStorageClock*>(raw);
    if (!path.starts_with("/sd/vault/") && path != apps::security_vault::VaultStore::kLegacy)
        return ReadByteFile(sc, path, out);
    if (!sc.IsSdMounted() || !sc.SdFs().IsMounted())
        return foundation::unexpected(foundation::Status{foundation::StatusCode::MediaRemoved});
    const auto stat = sc.Vfs().Stat(path, VfsStorageFileAdapter::SystemCaller());
    if (!stat)
        return foundation::unexpected(stat.error());
    if (stat->sizeBytes > out.size())
        return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    const auto n = ReadByteFile(sc, path, out);
    if (n && *n != stat->sizeBytes)
        return foundation::unexpected(foundation::Status{foundation::StatusCode::InputOutputError});
    return n;
}

[[nodiscard]] inline foundation::Status ScrubVaultFile(void* raw, std::string_view path) noexcept
{
    using namespace foundation;
    using Store = apps::security_vault::VaultStore;
    if (path != Store::kPath && path != Store::kLegacy)
        return StatusCode::AccessDenied;
    auto& fs = static_cast<TDeckStorageClock*>(raw)->Vfs();
    const auto caller = VfsStorageFileAdapter::SystemCaller();
    const auto stat = fs.Stat(path, caller);
    if (!stat)
        return stat.error();
    const auto file = fs.Open(path, GBX_OPEN_WRITE, caller);
    if (!file)
        return file.error();
    std::array<std::uint8_t, 256> zeros{};
    auto status = Status::ok();
    for (std::uint64_t off = 0; off < stat->sizeBytes; off += zeros.size())
    {
        const auto len =
            static_cast<std::size_t>(std::min<std::uint64_t>(stat->sizeBytes - off, zeros.size()));
        const auto n = fs.Write(*file, caller.processId, off, {zeros.data(), len});
        if (!n || *n != len)
        {
            status = StatusCode::InputOutputError;
            break;
        }
    }
    if (status.is_ok())
        status = fs.Sync(*file, caller.processId);
    const auto closed = fs.Close(*file, caller.processId);
    if (!status.is_ok())
        return status;
    if (!closed.is_ok())
        return closed;
    status = fs.Unlink(path, caller);
    return status.is_ok() ? fs.SyncMount(path, caller) : status;
}

inline apps::security_vault::VaultClipboardHooks
ClipboardHooks(TDeckLiveServices& services) noexcept
{
    using Clip = environment::input_method_service::SystemClipboard;
    return {&services.Clipboard(),
            [](void* raw, std::string_view text, std::uint64_t now, std::uint64_t ttl) noexcept
            {
                return text.size() <= Clip::kMaxEntryBytes &&
                       static_cast<Clip*>(raw)->Copy(text, now, true, ttl);
            },
            [](void* raw, std::uint64_t now) noexcept
            { (void)static_cast<Clip*>(raw)->ExpireDue(now); },
            [](void* raw) noexcept { static_cast<Clip*>(raw)->OnScreenLocked(); }};
}
} // namespace gbx::system_image::detail
