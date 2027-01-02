// Gearbox6 OS — independent bounded on-disk FIFO for each radio protocol.
#pragma once
#include "TDeckShellBridge.hpp"
#include "gbx/Api/MeshRadio/DeliveryReceipt.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Crc32.hpp"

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
        if (m_buf.size() < 8192 + kBytes + foundation::CheckpointHeader::kEncodedBytes)
            return Code::BufferTooSmall;
        m_frames = {};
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
        if (m_buf.size() < 8192 + kBytes + foundation::CheckpointHeader::kEncodedBytes)
            return Code::BufferTooSmall;
        if (wire.empty() || wire.size() > 256 || m_frames.size() + 2 + wire.size() > kBytes)
            return Code::QueueFull;
        auto dest = m_buf.subspan(4096);
        std::copy(m_frames.begin(), m_frames.end(), dest.begin());
        foundation::write_little_endian_u16(dest.data() + m_frames.size(), wire.size());
        std::copy(wire.begin(), wire.end(), dest.begin() + m_frames.size() + 2);
        return Save(dest.first(m_frames.size() + 2 + wire.size()));
    }
    [[nodiscard]] Status Pop() noexcept
    {
        return m_frames.empty() ? Status{Code::InvalidState}
                                : Save(m_frames.subspan(2 + Front().size()));
    }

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
    using Protocol = api::mesh_radio::MeshProtocolKind;
    using Receipt = api::mesh_radio::DeliveryReceipt;

    // Only one durable head can be in flight. A failed Pop retries disk I/O alone.
    std::uint64_t m_nextReplay{};
    std::uint32_t m_packet{}, m_target{};
    Protocol m_protocol{};
    bool m_checkQueue{true}, m_popPending{}, m_submitting{}, m_needsAck{};

    bool Observe(const Receipt& receipt) noexcept
    {
        if (!m_packet || receipt.packet_id.raw() != m_packet || receipt.protocol != m_protocol)
            return false;
        if (m_popPending)
            return true;
        if (receipt.is_permanent_failure())
            m_packet = 0;
        else if (m_needsAck ? receipt.is_confirmed_delivered() &&
                                  receipt.reporting_node.node_number_32().raw() == m_target
                            : receipt.stage == api::mesh_radio::DeliveryStage::TransmittedOverAir)
        {
            m_popPending = true;
            m_nextReplay = 0;
        }
        return true;
    }

    // The wire contains the original sender, target and monotonically assigned UI packet ID.
    // Reserve the upper half of the ID space for retransmissions across daemon restarts.
    static std::uint32_t Identity(std::span<const std::uint8_t> wire) noexcept
    {
        return foundation::Crc32::Compute(wire.size() >= 4 ? wire.first(wire.size() - 4) : wire) |
               0x80000000U;
    }

    template <class Transmit>
    void Replay(Transmit transmit, std::uint64_t now, TDeckStorageClock& sc,
                std::span<std::uint8_t> cache, apps::desktop_shell::DesktopShellLiveContext& ctx,
                Protocol protocol) noexcept
    {
        if (!m_checkQueue || now < m_nextReplay)
            return;
        m_nextReplay = now + 5000;
        MeshQueue queue{sc, cache, m_popPending ? m_protocol : protocol};
        if (!queue.Load().is_ok())
        {
            (void)ctx.meshStatus.assign("Radio queue unreadable");
            return;
        }
        const auto frame = queue.Front();
        if (m_popPending)
        {
            if (frame.empty() || Identity(frame) != m_packet || !queue.Pop().is_ok())
            {
                (void)ctx.meshStatus.assign("Queue update failed");
                return;
            }
            m_popPending = false;
            m_packet = 0;
            (void)ctx.meshStatus.assign("Radio queue delivered");
            ctx.meshChanged = true;
            return;
        }
        m_checkQueue = !frame.empty();
        if (!m_checkQueue)
            return;
        m_packet = Identity(frame);
        m_protocol = protocol;
        m_submitting = true;
        const auto st = transmit(protocol, frame);
        m_submitting = false;
        if (!st.is_ok())
        {
            m_packet = 0;
            return;
        }
        m_nextReplay = now + 15000;
        (void)ctx.meshStatus.assign("Radio queue submitted");
        ctx.meshChanged = true;
    }
};
} // namespace gbx::system_image::detail
