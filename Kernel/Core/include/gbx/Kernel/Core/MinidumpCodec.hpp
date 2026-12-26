/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Core)
 * Module: GbxKernelCore
 * File:   MinidumpCodec.hpp
 *
 * Declares MinidumpCodec, a CRC-32 sealed binary serializer and deserializer
 * for GbxCrashMinidump records. Stateless and zero-allocation; callers supply
 * bounded byte spans.
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Foundation/Expected.hpp"
#include "gbx/Kernel/Abi/Core/CrashReport.h"

namespace gbx::kernel::core
{

/// CRC-32 sealed binary serializer and deserializer for GbxCrashMinidump records.
class MinidumpCodec
{
public:
    static constexpr std::uint32_t kSchemaVersion = 1U;
    static constexpr std::size_t kHeaderBytes = 12U;
    static constexpr std::size_t kTrailerBytes = 4U;

    /// Encodes dump into outBuffer with header and trailing CRC-32; returns bytes written.
    [[nodiscard]] static foundation::Expected<std::size_t>
    Serialize(const GbxCrashMinidump& dump, std::span<std::uint8_t> outBuffer) noexcept;

    /// Validates header, schema version, length, and CRC-32 before decoding inBuffer.
    [[nodiscard]] static foundation::Expected<GbxCrashMinidump>
    Deserialize(std::span<const std::uint8_t> inBuffer) noexcept;
};

} // namespace gbx::kernel::core
