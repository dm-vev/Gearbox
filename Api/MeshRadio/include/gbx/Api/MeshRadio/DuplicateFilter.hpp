#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::foundation
{
class BinaryReader;
class BinaryWriter;
} // namespace gbx::foundation

namespace gbx::api::mesh_radio
{

struct DuplicateEntry
{
    std::uint32_t senderNode32{0U};
    std::uint32_t packetId{0U};
    std::uint64_t seenAtMs{0ULL};
    bool valid{false};
};

// Fixed 128-slot TTL ring filter suppressing flooded LoRa packet duplicates across restarts.
class DuplicateFilter
{
public:
    static constexpr std::size_t kCapacity = 128U;
    static constexpr std::uint64_t kDefaultTtlMs = 600000ULL;
    static constexpr std::uint32_t kCheckpointMagic = 0x54444D47U;
    static constexpr std::uint32_t kCheckpointSchemaVersion = 1U;
    static constexpr std::size_t kPayloadHeaderBytes = 20U;
    static constexpr std::size_t kEntryWireBytes = 17U;
    static constexpr std::size_t kMaxSerializedPayloadBytes =
        kPayloadHeaderBytes + kCapacity * kEntryWireBytes;
    static constexpr std::size_t kMaxCheckpointBytes =
        foundation::CheckpointHeader::kEncodedBytes + kMaxSerializedPayloadBytes;

    explicit DuplicateFilter(std::uint64_t ttlMs = kDefaultTtlMs) noexcept;

    // Returns true if packet is unique and recorded, false if already seen within TTL.
    [[nodiscard]] bool Observe(std::uint32_t senderNode32, std::uint32_t packetId,
                               std::uint64_t nowMs) noexcept;

    [[nodiscard]] bool Contains(std::uint32_t senderNode32, std::uint32_t packetId,
                                std::uint64_t nowMs) const noexcept;

    [[nodiscard]] std::size_t PruneExpired(std::uint64_t nowMs) noexcept;

    void Clear() noexcept;
    void SetTtlMs(std::uint64_t ttlMs) noexcept;

    [[nodiscard]] foundation::Expected<std::size_t>
    SaveCheckpoint(std::span<std::uint8_t> destination,
                   std::span<std::uint8_t> scratch) const noexcept;

    [[nodiscard]] foundation::Status
    RestoreCheckpoint(std::span<const std::uint8_t> envelopeBytes) noexcept;

    [[nodiscard]] std::uint64_t TtlMs() const noexcept { return m_ttlMs; }
    [[nodiscard]] std::size_t ActiveCount(std::uint64_t nowMs) const noexcept;
    [[nodiscard]] std::size_t StoredCount() const noexcept { return m_storedCount; }
    [[nodiscard]] std::uint64_t DuplicatesDropped() const noexcept { return m_duplicatesDropped; }

private:
    [[nodiscard]] bool IsExpired(const DuplicateEntry& entry, std::uint64_t nowMs) const noexcept;
    [[nodiscard]] foundation::Status
    SerializePayload(foundation::BinaryWriter& writer) const noexcept;
    [[nodiscard]] static foundation::Status DecodeEntry(foundation::BinaryReader& reader,
                                                        DuplicateEntry& outEntry) noexcept;

    std::array<DuplicateEntry, kCapacity> m_entries{};
    std::size_t m_writeCursor{0U};
    std::size_t m_storedCount{0U};
    std::uint64_t m_ttlMs{kDefaultTtlMs};
    std::uint64_t m_duplicatesDropped{0ULL};
};

} // namespace gbx::api::mesh_radio
