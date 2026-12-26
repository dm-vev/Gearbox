/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiCompanion
 * File:   BridgeFrameHeader.hpp
 *
 * Layer 2 companion bridge protocol, sync, mail, RSS, and AI API header for bridge frame header.
 * Primary types: StreamDomain, FrameOpcode, CompressionFlag, BridgeFrameHeader.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>

#include "gbx/Api/Companion/BridgeEndpointConfig.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Flags.hpp"
#include "gbx/Foundation/Status.hpp"

namespace gbx::api::companion {

enum class StreamDomain : std::uint8_t {
  Control = 0,
  Telegram = 1,
  Mail = 2,
  Rss = 3,
  Pim = 4,
  AiAssistant = 5,
  MediaProxy = 6,
  EncryptedBackup = 7,
};

enum class FrameOpcode : std::uint8_t {
  ClientHello = 1,
  ServerHello = 2,
  Ping = 3,
  Pong = 4,
  OpenStream = 5,
  DataPayload = 6,
  EndOfStream = 7,
  ResetStream = 8,
  CursorCommitAck = 9,
  OutboxPush = 10,
  OutboxAck = 11,
};

enum class CompressionFlag : std::uint32_t {
  None = 0U,
  ZstdCompressed = (1U << 0),
  ZstdPresetDictionary = (1U << 1),
  FinalRecordBoundary = (1U << 2),
  UrgentInteractive = (1U << 3),
};

using CompressionFlags = foundation::Flags<CompressionFlag>;

[[nodiscard]] constexpr CompressionFlags operator|(CompressionFlag lhs,
                                                   CompressionFlag rhs) noexcept {
  return CompressionFlags{lhs} | CompressionFlags{rhs};
}

// 20-byte big-endian multiplexed binary frame header carried over `gearbox-bridge` TLS / WebSocket
// connections with bounded 256 KB frame lengths and end-to-end IEEE CRC32 payload integrity.
struct BridgeFrameHeader {
  static constexpr std::uint16_t kMagicPrefix = 0x4742U;  // "GB"
  static constexpr std::uint8_t kProtocolVersion = 1U;
  static constexpr std::size_t kWireHeaderBytes = 20U;
  static constexpr std::uint32_t kMaxFramePayloadBytes = 262'144U;

  StreamDomain domain{StreamDomain::Control};
  FrameOpcode opcode{FrameOpcode::DataPayload};
  CompressionFlags compression_flags{};
  std::uint32_t stream_id{0U};
  std::uint32_t payload_length{0U};
  std::uint32_t payload_crc32{0U};

  [[nodiscard]] static constexpr BridgeFrameHeader make_for_payload(
      StreamDomain target_domain, FrameOpcode frame_opcode, std::uint32_t logical_stream_id,
      std::span<const std::uint8_t> payload,
      CompressionFlags flags = {}) noexcept {
    BridgeFrameHeader hdr{};
    hdr.domain = target_domain;
    hdr.opcode = frame_opcode;
    hdr.compression_flags = flags;
    hdr.stream_id = logical_stream_id;
    hdr.payload_length = static_cast<std::uint32_t>(payload.size());
    hdr.payload_crc32 =
        payload.empty() ? 0U : foundation::crc32_ieee(payload.data(), payload.size());
    return hdr;
  }

  // Serializes the 20-byte network-order frame header including a trailing 16-bit header check.
  constexpr void encode_wire(std::span<std::uint8_t, kWireHeaderBytes> out_wire) const noexcept {
    foundation::write_big_endian_u16(out_wire.data() + 0U, kMagicPrefix);
    out_wire[2] = kProtocolVersion;
    out_wire[3] = static_cast<std::uint8_t>(domain);
    out_wire[4] = static_cast<std::uint8_t>(opcode);
    out_wire[5] = static_cast<std::uint8_t>(compression_flags.bits() & 0xFFU);
    foundation::write_big_endian_u32(out_wire.data() + 6U, stream_id);
    foundation::write_big_endian_u32(out_wire.data() + 10U, payload_length);
    foundation::write_big_endian_u32(out_wire.data() + 14U, payload_crc32);
    const std::uint32_t hdr_crc = foundation::crc32_ieee(out_wire.data(), 18U);
    foundation::write_big_endian_u16(out_wire.data() + 18U,
                                     static_cast<std::uint16_t>(hdr_crc & 0xFFFFU));
  }

  [[nodiscard]] static foundation::Expected<BridgeFrameHeader> decode_wire(
      std::span<const std::uint8_t> wire_bytes) noexcept {
    if (wire_bytes.size() < kWireHeaderBytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::BufferTooSmall});
    }
    if (foundation::read_big_endian_u16(wire_bytes.data()) != kMagicPrefix) {
      return foundation::unexpected(make_companion_error(CompanionError::FrameHeaderCorrupt));
    }
    if (wire_bytes[2] != kProtocolVersion) {
      return foundation::unexpected(
          foundation::Status{foundation::StatusCode::SchemaVersionMismatch});
    }
    const std::uint16_t expected_hdr_tag =
        foundation::read_big_endian_u16(wire_bytes.data() + 18U);
    const auto computed_hdr_tag =
        static_cast<std::uint16_t>(foundation::crc32_ieee(wire_bytes.data(), 18U) & 0xFFFFU);
    if (expected_hdr_tag != computed_hdr_tag) {
      return foundation::unexpected(make_companion_error(CompanionError::FrameHeaderCorrupt));
    }

    const std::uint32_t len = foundation::read_big_endian_u32(wire_bytes.data() + 10U);
    if (len > kMaxFramePayloadBytes) {
      return foundation::unexpected(foundation::Status{foundation::StatusCode::MessageTooLarge});
    }

    BridgeFrameHeader hdr{};
    hdr.domain = static_cast<StreamDomain>(wire_bytes[3]);
    hdr.opcode = static_cast<FrameOpcode>(wire_bytes[4]);
    hdr.compression_flags = CompressionFlags{static_cast<std::uint32_t>(wire_bytes[5])};
    hdr.stream_id = foundation::read_big_endian_u32(wire_bytes.data() + 6U);
    hdr.payload_length = len;
    hdr.payload_crc32 = foundation::read_big_endian_u32(wire_bytes.data() + 14U);
    return hdr;
  }

  [[nodiscard]] constexpr foundation::Status verify_payload(
      std::span<const std::uint8_t> received_payload) const noexcept {
    if (received_payload.size() != payload_length) {
      return foundation::StatusCode::MalformedPayload;
    }
    if (payload_length == 0U) {
      return (payload_crc32 == 0U) ? foundation::Status::ok()
                                   : make_companion_error(CompanionError::FramePayloadCrcMismatch);
    }
    const std::uint32_t actual =
        foundation::crc32_ieee(received_payload.data(), received_payload.size());
    return (actual == payload_crc32)
               ? foundation::Status::ok()
               : make_companion_error(CompanionError::FramePayloadCrcMismatch);
  }

  [[nodiscard]] constexpr bool is_zstd_compressed() const noexcept {
    return compression_flags.has(CompressionFlag::ZstdCompressed);
  }

  [[nodiscard]] constexpr bool operator==(const BridgeFrameHeader&) const noexcept = default;
};

static_assert(BridgeFrameHeader::kWireHeaderBytes == 20U);

}  // namespace gbx::api::companion
