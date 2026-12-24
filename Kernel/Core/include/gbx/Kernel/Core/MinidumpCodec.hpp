#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Kernel/Abi/Core/CrashReport.h"

namespace gbx::kernel::core
{

// CRC-32 sealed binary serializer and deserializer for GbxCrashMinidump records.
class MinidumpCodec
{
public:
    static constexpr std::uint32_t kSchemaVersion = 1U;
    static constexpr std::size_t kHeaderBytes = 12U;
    static constexpr std::size_t kTrailerBytes = 4U;

    [[nodiscard]] static foundation::Expected<std::size_t>
    Serialize(const GbxCrashMinidump& dump, std::span<std::uint8_t> outBuffer) noexcept;

    [[nodiscard]] static foundation::Expected<GbxCrashMinidump>
    Deserialize(std::span<const std::uint8_t> inBuffer) noexcept;
};

} // namespace gbx::kernel::core
