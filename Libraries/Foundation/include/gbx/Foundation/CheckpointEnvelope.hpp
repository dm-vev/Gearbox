#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::foundation
{

struct CheckpointHeader
{
    static constexpr std::size_t kEncodedBytes = 16U;

    std::uint32_t magic{0U};
    std::uint32_t schemaVersion{0U};
    std::uint32_t payloadBytes{0U};
    std::uint32_t payloadCrc32{0U};
};

// Reusable CRC-32 sealed suspend/resume binary envelope for services and apps.
class CheckpointEnvelope
{
public:
    [[nodiscard]] static Expected<std::size_t> Seal(std::uint32_t magic,
                                                    std::uint32_t schemaVersion,
                                                    std::span<const std::uint8_t> payload,
                                                    std::span<std::uint8_t> destination) noexcept;

    [[nodiscard]] static Expected<std::span<const std::uint8_t>>
    Verify(std::uint32_t expectedMagic, std::uint32_t expectedSchemaVersion,
           std::span<const std::uint8_t> envelopeBytes,
           CheckpointHeader* outHeader = nullptr) noexcept;
};

} // namespace gbx::foundation
