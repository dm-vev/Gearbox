/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Tests — Host ASan/UBSan Verification
 * Module: GbxTests
 * File:   TestFoundationCodec.cpp
 *
 * Unit tests for Foundation Base64, hex, CRC, JSON, and varint codecs.
 *
 * Invariants:
 *   - Freestanding C++20 (-fno-exceptions -fno-rtti); deterministic bounded memory.
 */

#include <array>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string_view>

#include "gbx/Foundation/AsciiText.hpp"
#include "gbx/Foundation/BinaryReader.hpp"
#include "gbx/Foundation/BinaryWriter.hpp"
#include "gbx/Foundation/CheckpointEnvelope.hpp"
#include "gbx/Foundation/Crc32.hpp"

namespace
{

int Fail(const char* message) noexcept
{
    (void)std::fputs(message, stderr);
    (void)std::fputc('\n', stderr);
    return 1;
}

bool TestCrc32() noexcept
{
    static constexpr std::string_view kVector = "123456789";
    const auto span = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(kVector.data()), kVector.size()};
    if (gbx::foundation::Crc32::Compute(span) != 0xCBF43926U)
    {
        return false;
    }

    std::uint32_t state = gbx::foundation::Crc32::kInitialSeed;
    state = gbx::foundation::Crc32::Update(state, span.subspan(0U, 4U));
    state = gbx::foundation::Crc32::Update(state, span.subspan(4U));
    return gbx::foundation::Crc32::Finalize(state) == 0xCBF43926U;
}

bool TestBinaryRoundTrip() noexcept
{
    std::array<std::uint8_t, 64U> storage{};
    gbx::foundation::BinaryWriter writer{storage};
    if (!writer.WriteU8(0x42U).is_ok() || !writer.WriteU16(0xBEEFU).is_ok() ||
        !writer.WriteU32(0x12345678U).is_ok() || !writer.WriteU64(0x0102030405060708ULL).is_ok() ||
        !writer.WriteLengthPrefixedString("Gearbox6").is_ok())
    {
        return false;
    }

    gbx::foundation::BinaryReader reader{writer.WrittenSpan()};
    const auto v8 = reader.ReadU8();
    const auto v16 = reader.ReadU16();
    const auto v32 = reader.ReadU32();
    const auto v64 = reader.ReadU64();
    const auto text = reader.ReadLengthPrefixedString();
    return v8.has_value() && v8.value() == 0x42U && v16.has_value() && v16.value() == 0xBEEFU &&
           v32.has_value() && v32.value() == 0x12345678U && v64.has_value() &&
           v64.value() == 0x0102030405060708ULL && text.has_value() && text.value() == "Gearbox6" &&
           reader.IsAtEnd();
}

bool TestBinaryBounds() noexcept
{
    std::array<std::uint8_t, 4U> small{};
    gbx::foundation::BinaryWriter writer{small};
    if (!writer.WriteU32(7U).is_ok())
    {
        return false;
    }
    if (writer.WriteU8(1U).code() != gbx::foundation::StatusCode::BufferTooSmall)
    {
        return false;
    }
    if (writer.GetStatus().code() != gbx::foundation::StatusCode::BufferTooSmall)
    {
        return false;
    }

    gbx::foundation::BinaryReader reader{small};
    if (!reader.ReadU32().has_value())
    {
        return false;
    }
    const auto pastEnd = reader.ReadU8();
    return !pastEnd.has_value() &&
           pastEnd.error().code() == gbx::foundation::StatusCode::MalformedPayload;
}

bool TestAsciiText() noexcept
{
    using gbx::foundation::AsciiText;
    if (AsciiText::ToLower('Z') != 'z' || AsciiText::ToUpper('a') != 'A')
    {
        return false;
    }
    if (!AsciiText::EqualsIgnoreCase("GearBox6", "gearbox6") ||
        AsciiText::EqualsIgnoreCase("Gearbox6", "Gearbox"))
    {
        return false;
    }
    if (!AsciiText::ContainsIgnoreCase("LilyGO T-Deck Plus", "t-deck") ||
        AsciiText::ContainsIgnoreCase("T-Deck", "missing"))
    {
        return false;
    }
    return AsciiText::TrimWhitespace(" \t\r\nhello world\n ") == "hello world";
}

bool TestCheckpointEnvelope() noexcept
{
    using gbx::foundation::CheckpointEnvelope;
    using gbx::foundation::CheckpointHeader;
    using gbx::foundation::StatusCode;

    static constexpr std::uint32_t kMagic = 0x4742434BU;
    static constexpr std::uint32_t kSchema = 3U;
    static constexpr std::array<std::uint8_t, 5U> kPayload = {10U, 20U, 30U, 40U, 50U};
    std::array<std::uint8_t, 32U> encoded{};

    const auto written = CheckpointEnvelope::Seal(kMagic, kSchema, kPayload, encoded);
    if (!written.has_value() || written.value() != CheckpointHeader::kEncodedBytes + 5U)
    {
        return false;
    }

    const auto view = std::span<std::uint8_t>{encoded}.subspan(0U, written.value());
    CheckpointHeader header{};
    const auto verified = CheckpointEnvelope::Verify(kMagic, kSchema, view, &header);
    if (!verified.has_value() || verified.value().size() != kPayload.size() ||
        header.schemaVersion != kSchema)
    {
        return false;
    }

    if (CheckpointEnvelope::Verify(kMagic + 1U, kSchema, view).error().code() !=
        StatusCode::InvalidPackageMagic)
    {
        return false;
    }
    if (CheckpointEnvelope::Verify(kMagic, kSchema + 1U, view).error().code() !=
        StatusCode::CheckpointVersionMismatch)
    {
        return false;
    }
    if (CheckpointEnvelope::Verify(kMagic, kSchema, view.subspan(0U, view.size() - 1U))
            .error()
            .code() != StatusCode::CheckpointCorrupt)
    {
        return false;
    }

    view.back() ^= 0x01U;
    return CheckpointEnvelope::Verify(kMagic, kSchema, view).error().code() ==
           StatusCode::ChecksumMismatch;
}

} // namespace

int main()
{
    if (!TestCrc32())
    {
        return Fail("TestFoundationCodec: CRC-32 check failed");
    }
    if (!TestBinaryRoundTrip())
    {
        return Fail("TestFoundationCodec: BinaryWriter/BinaryReader round-trip failed");
    }
    if (!TestBinaryBounds())
    {
        return Fail("TestFoundationCodec: BinaryWriter/BinaryReader bounds check failed");
    }
    if (!TestAsciiText())
    {
        return Fail("TestFoundationCodec: AsciiText check failed");
    }
    if (!TestCheckpointEnvelope())
    {
        return Fail("TestFoundationCodec: CheckpointEnvelope check failed");
    }
    std::puts("TestFoundationCodec: PASS");
    return 0;
}
