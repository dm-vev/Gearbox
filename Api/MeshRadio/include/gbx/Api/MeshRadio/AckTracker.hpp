#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "gbx/Api/MeshRadio/DeliveryReceipt.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::mesh_radio
{

enum class AckPollAction : std::uint8_t
{
    None = 0U,
    RetryDue = 1U,
    Exhausted = 2U,
};

struct PendingAckEntry
{
    PacketId packetId{};
    MeshProtocolKind protocol{MeshProtocolKind::Meshtastic};
    NodeIdentity recipient{};
    std::uint64_t firstSentAtMs{0ULL};
    std::uint64_t lastSentAtMs{0ULL};
    std::uint64_t nextRetryAtMs{0ULL};
    std::uint8_t attempts{0U};
    std::uint8_t maxAttempts{4U};
    bool relayedHeard{false};
    bool active{false};
};

// Fixed 32-slot pending ACK tracker with RTT calculation, exponential retry backoff,
// and terminal exhaustion receipts.
class AckTracker
{
public:
    static constexpr std::size_t kCapacity = 32U;
    static constexpr std::uint64_t kDefaultBaseBackoffMs = 500ULL;
    static constexpr std::uint64_t kDefaultMaxBackoffMs = 8000ULL;
    static constexpr std::uint8_t kDefaultMaxAttempts = 4U;

    AckTracker() noexcept = default;

    [[nodiscard]] static constexpr std::uint64_t
    ComputeBackoffMs(std::uint8_t attemptNumber, std::uint64_t baseMs = kDefaultBaseBackoffMs,
                     std::uint64_t maxMs = kDefaultMaxBackoffMs) noexcept
    {
        if (attemptNumber == 0U)
        {
            return baseMs;
        }
        const std::uint32_t shift = (attemptNumber - 1U) < 6U ? (attemptNumber - 1U) : 6U;
        const std::uint64_t scaled = baseMs << shift;
        return scaled > maxMs ? maxMs : scaled;
    }

    [[nodiscard]] foundation::Status Track(PacketId packetId, MeshProtocolKind protocol,
                                           const NodeIdentity& recipient, std::uint64_t nowMs,
                                           std::uint8_t maxAttempts = kDefaultMaxAttempts) noexcept;

    [[nodiscard]] foundation::Expected<DeliveryReceipt>
    MarkRelayed(PacketId packetId, const NodeIdentity& reporter, std::uint64_t nowMs) noexcept;

    [[nodiscard]] foundation::Expected<DeliveryReceipt>
    Acknowledge(PacketId packetId, const NodeIdentity& reporter, std::int16_t rssiDbm,
                std::int8_t snrQuarterDb, std::uint64_t nowMs) noexcept;

    [[nodiscard]] AckPollAction PollRetryOrExpire(std::uint64_t nowMs,
                                                  DeliveryReceipt& outReceipt) noexcept;

    [[nodiscard]] const PendingAckEntry* Find(PacketId packetId) const noexcept;
    [[nodiscard]] std::size_t ActiveCount() const noexcept;
    void Clear() noexcept;

private:
    [[nodiscard]] std::size_t IndexOf(PacketId packetId) const noexcept;

    std::array<PendingAckEntry, kCapacity> m_entries{};
};

} // namespace gbx::api::mesh_radio
