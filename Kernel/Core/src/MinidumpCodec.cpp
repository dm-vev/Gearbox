/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 1 — Kernel (Core)
 * Module: GbxKernelCore
 * File:   MinidumpCodec.cpp
 *
 * Implements CRC-32 sealed serialization and deserialization for
 * GbxCrashMinidump using Foundation BinaryReader, BinaryWriter, and Crc32.
 * Strict bounds/schema checks; zero heap allocation.
 */

#include "gbx/Kernel/Core/MinidumpCodec.hpp"

#include <cstring>

#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace gbx::kernel::core
{

namespace
{

using foundation::Status;
using foundation::StatusCode;

[[nodiscard]] bool ReadU32(foundation::BinaryReader& r, std::uint32_t& out) noexcept
{
    const auto res = r.ReadU32();
    return res.has_value() && ((out = res.value()), true);
}

[[nodiscard]] bool ReadU64(foundation::BinaryReader& r, std::uint64_t& out) noexcept
{
    const auto res = r.ReadU64();
    return res.has_value() && ((out = res.value()), true);
}

[[nodiscard]] Status WritePayload(foundation::BinaryWriter& w, const GbxCrashMinidump& d) noexcept
{
    std::size_t nameLen = 0U;
    while (nameLen < sizeof(d.process_name) && d.process_name[nameLen] != '\0')
    {
        ++nameLen;
    }
    bool ok = w.WriteU32(d.struct_size).is_ok() && w.WriteU32(d.process_id).is_ok() &&
              w.WriteU32(d.thread_id).is_ok() &&
              w.WriteU32(static_cast<std::uint32_t>(d.reason)).is_ok() &&
              w.WriteU32(d.core_id).is_ok() && w.WriteU64(d.timestamp_ns).is_ok() &&
              w.WriteU64(d.instruction_pointer).is_ok() && w.WriteU64(d.stack_pointer).is_ok() &&
              w.WriteU64(d.fault_address).is_ok() &&
              w.WriteLengthPrefixedString({d.process_name, nameLen}).is_ok() &&
              w.WriteU32(d.backtrace_depth).is_ok();
    for (std::uint32_t i = 0U; ok && i < d.backtrace_depth; ++i)
    {
        ok = w.WriteU64(d.backtrace_addresses[i]).is_ok();
    }
    ok = ok && w.WriteU32(d.architecture_tag).is_ok() && w.WriteU32(d.arch_register_size).is_ok();
    if (ok && d.arch_register_size > 0U)
    {
        ok = w.WriteBytes({d.arch_register_bytes, d.arch_register_size}).is_ok();
    }
    return ok ? Status::ok()
              : (w.GetStatus().is_ok() ? Status{StatusCode::BufferTooSmall} : w.GetStatus());
}

[[nodiscard]] Status ReadPayload(foundation::BinaryReader& r, GbxCrashMinidump& d) noexcept
{
    std::uint32_t rawReason = 0U;
    const bool hdrOk = ReadU32(r, d.struct_size) && ReadU32(r, d.process_id) &&
                       ReadU32(r, d.thread_id) && ReadU32(r, rawReason) && ReadU32(r, d.core_id) &&
                       ReadU64(r, d.timestamp_ns) && ReadU64(r, d.instruction_pointer) &&
                       ReadU64(r, d.stack_pointer) && ReadU64(r, d.fault_address);
    if (!hdrOk)
    {
        return StatusCode::MalformedPayload;
    }
    if (d.struct_size != sizeof(GbxCrashMinidump))
    {
        return StatusCode::SchemaVersionMismatch;
    }
    d.magic = GBX_CRASH_MINIDUMP_MAGIC;
    d.reason = static_cast<GbxFaultReason>(rawReason);

    const auto nameRes = r.ReadLengthPrefixedString();
    if (!nameRes.has_value() || nameRes.value().size() >= sizeof(d.process_name))
    {
        return StatusCode::MalformedPayload;
    }
    if (!nameRes.value().empty())
    {
        std::memcpy(d.process_name, nameRes.value().data(), nameRes.value().size());
    }
    d.process_name[nameRes.value().size()] = '\0';

    if (!ReadU32(r, d.backtrace_depth) || d.backtrace_depth > GBX_CRASH_MAX_BACKTRACE)
    {
        return StatusCode::MalformedPayload;
    }
    for (std::uint32_t i = 0U; i < d.backtrace_depth; ++i)
    {
        if (!ReadU64(r, d.backtrace_addresses[i]))
        {
            return StatusCode::MalformedPayload;
        }
    }
    if (!ReadU32(r, d.architecture_tag) || !ReadU32(r, d.arch_register_size) ||
        d.arch_register_size > GBX_CRASH_MAX_ARCH_REGISTER_BYTES)
    {
        return StatusCode::MalformedPayload;
    }
    return d.arch_register_size > 0U ? r.ReadBytes({d.arch_register_bytes, d.arch_register_size})
                                     : Status::ok();
}

} // namespace

foundation::Expected<std::size_t>
MinidumpCodec::Serialize(const GbxCrashMinidump& dump, std::span<std::uint8_t> outBuffer) noexcept
{
    if (dump.magic != GBX_CRASH_MINIDUMP_MAGIC || dump.backtrace_depth > GBX_CRASH_MAX_BACKTRACE ||
        dump.arch_register_size > GBX_CRASH_MAX_ARCH_REGISTER_BYTES)
    {
        return Status{StatusCode::MalformedPayload};
    }
    if (outBuffer.size() < kHeaderBytes + kTrailerBytes)
    {
        return Status{StatusCode::BufferTooSmall};
    }
    foundation::BinaryWriter w(
        outBuffer.subspan(kHeaderBytes, outBuffer.size() - kHeaderBytes - kTrailerBytes));
    if (const Status st = WritePayload(w, dump); !st.is_ok())
    {
        return st;
    }
    const std::size_t payloadBytes = w.BytesWritten();
#if SIZE_MAX > UINT32_MAX
    if (payloadBytes > 0xFFFFFFFFULL)
    {
        return Status{StatusCode::OutOfRange};
    }
#endif
    foundation::BinaryWriter hdr(outBuffer.subspan(0U, kHeaderBytes));
    if (!hdr.WriteU32(GBX_CRASH_MINIDUMP_MAGIC).is_ok() || !hdr.WriteU32(kSchemaVersion).is_ok() ||
        !hdr.WriteU32(static_cast<std::uint32_t>(payloadBytes)).is_ok())
    {
        return Status{StatusCode::InternalError};
    }
    const std::size_t crcLen = kHeaderBytes + payloadBytes;
    const std::uint32_t crc = foundation::Crc32::Compute(outBuffer.subspan(0U, crcLen));
    foundation::BinaryWriter trailer(outBuffer.subspan(crcLen, kTrailerBytes));
    return trailer.WriteU32(crc).is_ok()
               ? foundation::Expected<std::size_t>{crcLen + kTrailerBytes}
               : foundation::Expected<std::size_t>{Status{StatusCode::InternalError}};
}

foundation::Expected<GbxCrashMinidump>
MinidumpCodec::Deserialize(std::span<const std::uint8_t> inBuffer) noexcept
{
    if (inBuffer.size() < kHeaderBytes + kTrailerBytes)
    {
        return Status{StatusCode::MalformedPayload};
    }
    foundation::BinaryReader hdr(inBuffer.subspan(0U, kHeaderBytes));
    std::uint32_t magic = 0U, version = 0U, payloadBytes = 0U, storedCrc = 0U;
    if (!ReadU32(hdr, magic) || !ReadU32(hdr, version) || !ReadU32(hdr, payloadBytes) ||
        magic != GBX_CRASH_MINIDUMP_MAGIC)
    {
        return Status{StatusCode::MalformedPayload};
    }
    if (version != kSchemaVersion)
    {
        return Status{StatusCode::SchemaVersionMismatch};
    }
    const std::size_t crcOffset = kHeaderBytes + static_cast<std::size_t>(payloadBytes);
    if (crcOffset + kTrailerBytes != inBuffer.size())
    {
        return Status{StatusCode::MalformedPayload};
    }
    foundation::BinaryReader trailer(inBuffer.subspan(crcOffset, kTrailerBytes));
    if (!ReadU32(trailer, storedCrc) ||
        storedCrc != foundation::Crc32::Compute(inBuffer.subspan(0U, crcOffset)))
    {
        return Status{StatusCode::ChecksumMismatch};
    }
    foundation::BinaryReader body(inBuffer.subspan(kHeaderBytes, payloadBytes));
    GbxCrashMinidump dump{};
    if (const Status st = ReadPayload(body, dump); !st.is_ok())
    {
        return st;
    }
    return body.IsAtEnd()
               ? foundation::Expected<GbxCrashMinidump>{dump}
               : foundation::Expected<GbxCrashMinidump>{Status{StatusCode::MalformedPayload}};
}

} // namespace gbx::kernel::core
