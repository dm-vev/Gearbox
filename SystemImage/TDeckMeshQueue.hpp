// Gearbox6 OS — independent bounded on-disk FIFO for each radio protocol.
#pragma once
#include "TDeckShellBridge.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"

namespace gbx::system_image::detail
{
class MeshQueue
{
    using Protocol = api::mesh_radio::MeshProtocolKind;
    using Bytes = std::span<const std::uint8_t>;
    using Status = foundation::Status;
    using Code = foundation::StatusCode;
    static constexpr std::uint32_t kMagic = 0x31514652U;
    static constexpr std::size_t kBytes = 8 * 258;

public:
    MeshQueue(TDeckStorageClock& sc, std::span<std::uint8_t> scratch, Protocol protocol) noexcept
        : m_sc(sc)
        , m_buf(scratch)
        , m_path(protocol == Protocol::MeshCore ? "/sd/outbox/mesh_mc.gbx"
                                                : "/sd/outbox/mesh_mt.gbx")
    {
    }
    [[nodiscard]] Status Load() noexcept
    {
        const auto n = ReadByteFile(m_sc, m_path, m_buf.first(4096));
        if (!n)
            return n.error().code() == Code::NotFound ? Status::ok() : n.error();
        auto data = foundation::CheckpointEnvelope::Verify(kMagic, 1, m_buf.first(*n));
        if (!data || data->size() > kBytes)
            return Code::CheckpointCorrupt;
        auto rest = *data;
        while (!rest.empty())
        {
            if (rest.size() < 2)
                return Code::CheckpointCorrupt;
            auto size = foundation::read_little_endian_u16(rest.data());
            if (!size || size > 256 || size + 2U > rest.size())
                return Code::CheckpointCorrupt;
            rest = rest.subspan(size + 2U);
        }
        m_frames = *data;
        return Status::ok();
    }
    Bytes Front() const noexcept
    {
        if (m_frames.empty())
            return {};
        return m_frames.subspan(2, foundation::read_little_endian_u16(m_frames.data()));
    }
    [[nodiscard]] Status Push(Bytes wire) noexcept
    {
        if (wire.empty() || wire.size() > 256 || m_frames.size() + 2 + wire.size() > kBytes)
            return Code::QueueFull;
        auto dest = m_buf.subspan(4096);
        std::copy(m_frames.begin(), m_frames.end(), dest.begin());
        foundation::write_little_endian_u16(dest.data() + m_frames.size(), wire.size());
        std::copy(wire.begin(), wire.end(), dest.begin() + m_frames.size() + 2);
        return Save(dest.first(m_frames.size() + 2 + wire.size()));
    }
    [[nodiscard]] Status Pop() noexcept { return Save(m_frames.subspan(2 + Front().size())); }

private:
    [[nodiscard]] Status Save(Bytes frames) noexcept
    {
        auto out = m_buf.subspan(8192);
        const auto n = foundation::CheckpointEnvelope::Seal(kMagic, 1, frames, out);
        return n ? WriteVfsFileHelper(m_sc, m_path, out.first(*n)) : n.error();
    }
    TDeckStorageClock& m_sc;
    std::span<std::uint8_t> m_buf;
    std::string_view m_path;
    Bytes m_frames{};
};
struct MeshReplay
{
    std::uint64_t m_nextReplay{};
    bool m_checkQueue{true}, m_popPending{};
    api::mesh_radio::MeshProtocolKind m_failedProtocol{};
    template <class Transmit>
    void Replay(Transmit transmit, std::uint64_t m_nowMs, TDeckStorageClock& m_sc,
                std::span<std::uint8_t> m_cache, apps::desktop_shell::DesktopShellLiveContext& ctx,
                api::mesh_radio::MeshProtocolKind protocol) noexcept
    {
        if (!m_checkQueue || m_nowMs < m_nextReplay)
            return;
        if (m_popPending)
            protocol = m_failedProtocol;
        m_nextReplay = m_nowMs + 5000;
        MeshQueue queue{m_sc, m_cache, protocol};
        if (!queue.Load().is_ok())
        {
            (void)ctx.meshStatus.assign("Radio queue unreadable");
            return;
        }
        const auto frame = queue.Front();
        if (frame.empty())
        {
            m_checkQueue = false;
            return;
        }
        if (!m_popPending && !transmit(protocol, frame).is_ok())
            return;
        m_popPending = !queue.Pop().is_ok();
        m_failedProtocol = protocol;
        (void)ctx.meshStatus.assign(m_popPending ? "Queue update failed" : "Radio queue submitted");
        ctx.meshChanged = true;
    }
};
} // namespace gbx::system_image::detail
