/*
 * Gearbox6 OS — Bare-Metal Hybrid Microkernel OS for Microcontrollers
 * Copyright (c) 2026 Gearbox6 Project
 *
 * Layer:  Layer 2 — Platform API (World1)
 * Module: GbxApiNetworking
 * File:   WebSocketStream.hpp
 *
 * Layer 2 IP, DNS, HTTP, TLS, SSH, WebSocket, and Wi-Fi burst API header for web socket stream.
 * Primary types: WebSocketOpcode, WebSocketCloseStatus, WebSocketDecodedHeader, WebSocketReceivedFrame.
 *
 * Invariants:
 *   - Pure Layer 2 C++20 (-fno-exceptions -fno-rtti); zero Kernel/Hardware includes.
 *   - Fixed-capacity freestanding contracts; zero unbounded heap allocation.
 */

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "gbx/Api/Networking/HttpHeader.hpp"
#include "gbx/Api/Networking/HttpRequest.hpp"
#include "gbx/Api/Networking/NetworkingError.hpp"
#include "gbx/Api/Networking/TcpStream.hpp"
#include "gbx/Api/Networking/TlsConfiguration.hpp"
#include "gbx/Api/Networking/TlsStream.hpp"
#include "gbx/Api/System/DescriptorHandle.hpp"
#include "gbx/Coroutines/Executor.hpp"
#include "gbx/Coroutines/Task.hpp"
#include "gbx/Foundation/ByteOrder.hpp"
#include "gbx/Foundation/Expected.hpp"
#include "gbx/Foundation/Optional.hpp"
#include "gbx/Foundation/Status.hpp"
#include "gbx/Foundation/Time.hpp"
#include "gbx/Foundation/Utf8.hpp"

namespace gbx::api::networking {

// RFC 6455 §5.2 WebSocket frame opcodes.
enum class WebSocketOpcode : std::uint8_t {
  Continuation = 0x0U,
  Text = 0x1U,
  Binary = 0x2U,
  Close = 0x8U,
  Ping = 0x9U,
  Pong = 0xAU,
};

[[nodiscard]] constexpr bool is_control_websocket_opcode(WebSocketOpcode opcode) noexcept {
  return (static_cast<std::uint8_t>(opcode) & 0x08U) != 0U;
}

[[nodiscard]] constexpr bool is_known_websocket_opcode(std::uint8_t raw_nibble) noexcept {
  switch (raw_nibble) {
    case 0x0U:
    case 0x1U:
    case 0x2U:
    case 0x8U:
    case 0x9U:
    case 0xAU:
      return true;
    default:
      return false;
  }
}

// RFC 6455 §7.4 standardized WebSocket close status codes.
enum class WebSocketCloseStatus : std::uint16_t {
  NormalClosure = 1000U,
  GoingAway = 1001U,
  ProtocolError = 1002U,
  UnsupportedPayloadData = 1003U,
  InvalidUtf8Payload = 1007U,
  PolicyViolation = 1008U,
  MessageTooBig = 1009U,
  MandatoryExtensionMissing = 1010U,
  InternalServerError = 1011U,
  ServiceRestart = 1012U,
  TryAgainLater = 1013U,
  BadGateway = 1014U,
};

// Decoded wire header metadata returned by `WebSocketWireCodec::decode_frame_header`.
struct WebSocketDecodedHeader {
  WebSocketOpcode opcode{WebSocketOpcode::Binary};
  bool final_fragment{true};
  bool masked{false};
  std::uint8_t header_bytes{0U};
  std::uint64_t payload_length{0ULL};
  std::array<std::uint8_t, 4U> masking_key{};
  WebSocketCloseStatus close_status{WebSocketCloseStatus::NormalClosure};
  bool has_close_status{false};
};

// Inbound frame descriptor returned by `WebSocketStream::read_frame`.
// When an inbound binary/text bridge frame exceeds `out_payload_buffer.size()`, `read_frame`
// NEVER truncates or desynchronizes the wire stream: it fills `out_payload_buffer`
// (`payload_length == out_payload_buffer.size()`), sets `frame_payload_complete = false` and
// `remaining_frame_payload_bytes = total_frame_payload_bytes - payload_length`, and subsequent
// calls to `read_frame_payload_chunk(...)` drain the rest of the frame cleanly in bounded chunks.
struct WebSocketReceivedFrame {
  WebSocketOpcode opcode{WebSocketOpcode::Binary};
  bool final_fragment{true};
  std::size_t payload_length{0U};
  WebSocketCloseStatus close_status{WebSocketCloseStatus::NormalClosure};
  std::uint64_t total_frame_payload_bytes{0ULL};
  std::uint64_t remaining_frame_payload_bytes{0ULL};
  bool frame_payload_complete{true};

  [[nodiscard]] constexpr bool is_text() const noexcept { return opcode == WebSocketOpcode::Text; }
  [[nodiscard]] constexpr bool is_binary() const noexcept {
    return opcode == WebSocketOpcode::Binary;
  }
  [[nodiscard]] constexpr bool is_ping() const noexcept { return opcode == WebSocketOpcode::Ping; }
  [[nodiscard]] constexpr bool is_pong() const noexcept { return opcode == WebSocketOpcode::Pong; }
  [[nodiscard]] constexpr bool is_close() const noexcept {
    return opcode == WebSocketOpcode::Close;
  }
  [[nodiscard]] constexpr bool is_message_complete() const noexcept {
    return final_fragment && frame_payload_complete;
  }
};

// Pure `constexpr` RFC 6455 wire frame-header encoder & validator (client-to-server frames are
// always masked with a CSPRNG 32-bit key per RFC 6455 §5.3; server-to-client masked frames,
// non-zero RSV bits, control frames > 125 bytes, fragmented control frames, non-minimal extended
// lengths, and forbidden wire Close status codes are deterministically rejected with `ProtocolError`).
class WebSocketWireCodec {
 public:
  static constexpr std::size_t kMinHeaderBytes = 2U;
  static constexpr std::size_t kMaxEncodedHeaderBytes = 14U;  // 2 + 8 extended len + 4 mask key
  static constexpr std::size_t kMaxControlFramePayloadBytes = 125U;

  WebSocketWireCodec() = delete;

  // RFC 6455 §7.4.1 / §7.4.2 wire close status validation:
  // Rejects reserved pseudo-codes `1004`, `1005` (No Status Rcvd), `1006` (Abnormal Closure),
  // `1015` (TLS Handshake), `< 1000`, `1016..2999`, and `>= 5000`.
  [[nodiscard]] static constexpr bool is_valid_wire_close_code(std::uint16_t status_code) noexcept {
    if (status_code >= 1000U && status_code <= 1003U) {
      return true;
    }
    if (status_code >= 1007U && status_code <= 1014U) {
      return true;
    }
    return status_code >= 3000U && status_code <= 4999U;
  }

  [[nodiscard]] static constexpr foundation::Status encode_client_frame_header(
      WebSocketOpcode opcode,
      bool final_fragment,
      std::uint64_t payload_length,
      std::array<std::uint8_t, 4U> masking_key,
      std::span<std::uint8_t> out_header_bytes,
      std::size_t& out_encoded_length) noexcept {
    if ((payload_length & (1ULL << 63U)) != 0ULL) {
      return foundation::StatusCode::ProtocolError;
    }
    if (is_control_websocket_opcode(opcode) &&
        (!final_fragment || payload_length > kMaxControlFramePayloadBytes)) {
      return foundation::StatusCode::ProtocolError;
    }
    if (opcode == WebSocketOpcode::Close && payload_length == 1ULL) {
      return foundation::StatusCode::ProtocolError;
    }
    const std::size_t needed = (payload_length <= 125ULL)
                                   ? 6U
                                   : ((payload_length <= 0xFFFFULL) ? 8U : 14U);
    if (out_header_bytes.size() < needed) {
      return foundation::StatusCode::BufferTooSmall;
    }

    out_header_bytes[0] = static_cast<std::uint8_t>(
        (final_fragment ? 0x80U : 0x00U) | (static_cast<std::uint8_t>(opcode) & 0x0FU));

    std::size_t mask_offset = 2U;
    if (payload_length <= 125ULL) {
      out_header_bytes[1] = static_cast<std::uint8_t>(0x80U | payload_length);
    } else if (payload_length <= 0xFFFFULL) {
      out_header_bytes[1] = static_cast<std::uint8_t>(0x80U | 126U);
      foundation::write_big_endian_u16(out_header_bytes.data() + 2U,
                                       static_cast<std::uint16_t>(payload_length));
      mask_offset = 4U;
    } else {
      out_header_bytes[1] = static_cast<std::uint8_t>(0x80U | 127U);
      foundation::write_big_endian_u64(out_header_bytes.data() + 2U, payload_length);
      mask_offset = 10U;
    }

    for (std::size_t idx = 0U; idx < 4U; ++idx) {
      out_header_bytes[mask_offset + idx] = masking_key[idx];
    }
    out_encoded_length = needed;
    return foundation::Status::ok();
  }

  // Decodes and strictly validates an RFC 6455 frame header from `wire_bytes`:
  //   - Returns `StatusCode::BufferTooSmall` if `wire_bytes` does not yet contain the full header.
  //   - Enforces `RSV1 == RSV2 == RSV3 == 0` when no extensions are negotiated.
  //   - Enforces server-to-client unmasked framing (`expect_masked == false` by default).
  //   - Enforces known opcodes, non-fragmented control frames `<= 125` bytes, minimal extended
  //     length encoding (`>= 126` for 16-bit, `> 65535` with MSB 0 for 64-bit), and Close frame
  //     payload / status-code rules (rejecting 1-byte Close payloads and invalid wire Close codes).
  [[nodiscard]] static constexpr foundation::Status decode_frame_header(
      std::span<const std::uint8_t> wire_bytes,
      WebSocketDecodedHeader& out_header,
      bool expect_masked = false,
      NetworkingError* out_specific_error = nullptr) noexcept {
    const auto fail_protocol = [&](NetworkingError reason) constexpr noexcept {
      if (out_specific_error != nullptr) {
        *out_specific_error = reason;
      }
      return foundation::Status{foundation::StatusCode::ProtocolError};
    };

    if (wire_bytes.size() < kMinHeaderBytes) {
      return foundation::StatusCode::BufferTooSmall;
    }

    const std::uint8_t b0 = wire_bytes[0];
    const std::uint8_t b1 = wire_bytes[1];

    if ((b0 & 0x70U) != 0U) {
      return fail_protocol(NetworkingError::WebSocketReservedBitsNonZero);
    }

    const std::uint8_t raw_opcode = static_cast<std::uint8_t>(b0 & 0x0FU);
    if (!is_known_websocket_opcode(raw_opcode)) {
      return fail_protocol(NetworkingError::WebSocketControlFrameInvalid);
    }

    const bool is_fin = (b0 & 0x80U) != 0U;
    const bool is_masked = (b1 & 0x80U) != 0U;
    if (is_masked != expect_masked) {
      return fail_protocol(NetworkingError::WebSocketServerFrameMasked);
    }

    const auto opcode = static_cast<WebSocketOpcode>(raw_opcode);
    const std::uint8_t len7 = static_cast<std::uint8_t>(b1 & 0x7FU);

    if (is_control_websocket_opcode(opcode) && (!is_fin || len7 > kMaxControlFramePayloadBytes)) {
      return fail_protocol(NetworkingError::WebSocketControlFrameInvalid);
    }

    const std::size_t base_hdr_len =
        (len7 <= 125U) ? 2U : ((len7 == 126U) ? 4U : 10U);
    const std::size_t total_hdr_len = base_hdr_len + (is_masked ? 4U : 0U);
    if (wire_bytes.size() < total_hdr_len) {
      return foundation::StatusCode::BufferTooSmall;
    }

    std::uint64_t payload_len = 0ULL;
    if (len7 <= 125U) {
      payload_len = len7;
    } else if (len7 == 126U) {
      payload_len = foundation::read_big_endian_u16(wire_bytes.data() + 2U);
      if (payload_len < 126ULL) {
        return fail_protocol(NetworkingError::WebSocketControlFrameInvalid);
      }
    } else {
      payload_len = foundation::read_big_endian_u64(wire_bytes.data() + 2U);
      if ((payload_len & (1ULL << 63U)) != 0ULL || payload_len <= 0xFFFFULL) {
        return fail_protocol(NetworkingError::WebSocketFramePayloadTooLarge);
      }
    }

    std::array<std::uint8_t, 4U> mask_key{};
    if (is_masked) {
      for (std::size_t idx = 0U; idx < 4U; ++idx) {
        mask_key[idx] = wire_bytes[base_hdr_len + idx];
      }
    }

    WebSocketCloseStatus parsed_close_status = WebSocketCloseStatus::NormalClosure;
    bool close_status_present = false;
    if (opcode == WebSocketOpcode::Close) {
      if (payload_len == 1ULL) {
        return fail_protocol(NetworkingError::WebSocketInvalidCloseCode);
      }
      if (payload_len >= 2ULL && wire_bytes.size() >= (total_hdr_len + 2U)) {
        const std::uint8_t c0 = static_cast<std::uint8_t>(
            wire_bytes[total_hdr_len] ^ (is_masked ? mask_key[0] : 0U));
        const std::uint8_t c1 = static_cast<std::uint8_t>(
            wire_bytes[total_hdr_len + 1U] ^ (is_masked ? mask_key[1] : 0U));
        const std::uint16_t raw_close_code =
            static_cast<std::uint16_t>((static_cast<std::uint16_t>(c0) << 8U) | c1);
        if (!is_valid_wire_close_code(raw_close_code)) {
          return fail_protocol(NetworkingError::WebSocketInvalidCloseCode);
        }
        parsed_close_status = static_cast<WebSocketCloseStatus>(raw_close_code);
        close_status_present = true;
      }
    }

    out_header = WebSocketDecodedHeader{
        opcode,
        is_fin,
        is_masked,
        static_cast<std::uint8_t>(total_hdr_len),
        payload_len,
        mask_key,
        parsed_close_status,
        close_status_present,
    };
    return foundation::Status::ok();
  }

  // Validates an unmasked RFC 6455 §5.5.1 Close frame payload (`0` bytes or `2-byte code + UTF-8`).
  [[nodiscard]] static constexpr foundation::Status decode_close_payload(
      std::span<const std::uint8_t> unmasked_close_payload,
      WebSocketCloseStatus& out_status,
      std::string_view& out_utf8_reason) noexcept {
    if (unmasked_close_payload.empty()) {
      out_status = WebSocketCloseStatus::NormalClosure;
      out_utf8_reason = {};
      return foundation::Status::ok();
    }
    if (unmasked_close_payload.size() == 1U ||
        unmasked_close_payload.size() > kMaxControlFramePayloadBytes) {
      return foundation::StatusCode::ProtocolError;
    }
    const std::uint16_t raw_code = foundation::read_big_endian_u16(unmasked_close_payload.data());
    if (!is_valid_wire_close_code(raw_code)) {
      return foundation::StatusCode::ProtocolError;
    }
    const std::string_view reason{
        reinterpret_cast<const char*>(unmasked_close_payload.data() + 2U),
        unmasked_close_payload.size() - 2U};
    std::size_t pos = 0U;
    while (pos < reason.size()) {
      const auto cp = foundation::utf8::decode_one(reason.substr(pos));
      if (!cp.valid || cp.byte_length == 0U) {
        return foundation::StatusCode::ProtocolError;
      }
      pos += cp.byte_length;
    }
    out_status = static_cast<WebSocketCloseStatus>(raw_code);
    out_utf8_reason = reason;
    return foundation::Status::ok();
  }

  static constexpr void apply_xor_mask_in_place(
      std::span<std::uint8_t> payload,
      std::array<std::uint8_t, 4U> masking_key,
      std::size_t stream_offset = 0U) noexcept {
    for (std::size_t idx = 0U; idx < payload.size(); ++idx) {
      payload[idx] = static_cast<std::uint8_t>(
          payload[idx] ^ masking_key[(stream_offset + idx) & 0x03U]);
    }
  }
};

// Move-only RAII RFC 6455 WebSocket client supporting both TLS-encrypted `wss://` (`TlsStream`)
// and plaintext LAN/loopback `ws://` (`TcpStream`) transports, with bounded partial/chunked frame
// payload streaming for large binary `gearbox-bridge` frames.
class WebSocketStream {
 public:
  static constexpr std::size_t kDefaultMaxFramePayloadBytes = 65'536U;

  WebSocketStream() noexcept = default;
  explicit WebSocketStream(system::DescriptorHandle ws_session_handle,
                           bool encrypted_tls = true) noexcept
      : ws_handle_(std::move(ws_session_handle)), is_tls_(encrypted_tls) {}

  WebSocketStream(const WebSocketStream&) = delete;
  WebSocketStream& operator=(const WebSocketStream&) = delete;
  WebSocketStream(WebSocketStream&&) noexcept = default;
  WebSocketStream& operator=(WebSocketStream&&) noexcept = default;
  ~WebSocketStream() noexcept = default;

  // Resolves, connects, performs TLS 1.3 handshake when `wss_or_ws_url` uses `wss://` (or connects
  // directly over plaintext `TcpStream` when `wss_or_ws_url` uses `ws://` on trusted LAN/loopback!),
  // and completes the RFC 6455 `Sec-WebSocket-Accept` HTTP/1.1 Upgrade handshake.
  [[nodiscard]] static foundation::Expected<WebSocketStream> connect(
      std::string_view wss_or_ws_url,
      const TlsConfiguration& tls_configuration = {},
      const HttpHeaderCollection& extra_upgrade_headers = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Explicit plaintext `ws://` convenience entry point rejecting `wss://` URLs if TLS is undesired.
  [[nodiscard]] static foundation::Expected<WebSocketStream> connect_plaintext(
      std::string_view ws_url,
      const HttpHeaderCollection& extra_upgrade_headers = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Non-coroutine thin wrapper eagerly capturing `wss_or_ws_url`, `tls_configuration`, and
  // `extra_upgrade_headers` before suspension so default `= {}` temporaries and `string_view` URLs
  // never dangle across lazy `Task` scheduling.
  [[nodiscard]] static coroutines::Task<foundation::Expected<WebSocketStream>> async_connect(
      std::string_view wss_or_ws_url,
      const TlsConfiguration& tls_configuration = {},
      const HttpHeaderCollection& extra_upgrade_headers = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    const auto parsed = ParsedUrl::parse(wss_or_ws_url);
    const bool uses_tls = parsed.has_value() && parsed.value().uses_tls();
    auto pending =
        begin_async_connect(wss_or_ws_url, tls_configuration, extra_upgrade_headers, deadline);
    return complete_async_connect(std::move(pending), uses_tls, executor, deadline);
  }

  // Upgrades an already-established `TlsStream` (`wss://`) to RFC 6455 WebSocket framing.
  [[nodiscard]] static foundation::Expected<WebSocketStream> upgrade_tls_stream(
      TlsStream established_tls,
      std::string_view host_header,
      std::string_view request_path,
      const HttpHeaderCollection& extra_upgrade_headers = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<WebSocketStream>>
  async_upgrade_tls_stream(
      TlsStream established_tls,
      std::string_view host_header,
      std::string_view request_path,
      const HttpHeaderCollection& extra_upgrade_headers = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto pending = begin_async_upgrade_tls_stream(
        std::move(established_tls), host_header, request_path, extra_upgrade_headers, deadline);
    return complete_async_connect(std::move(pending), true, executor, deadline);
  }

  // Upgrades an already-established plaintext `TcpStream` (`ws://` LAN / loopback) to RFC 6455
  // WebSocket framing without TLS overhead.
  [[nodiscard]] static foundation::Expected<WebSocketStream> upgrade_tcp_stream(
      TcpStream established_tcp,
      std::string_view host_header,
      std::string_view request_path,
      const HttpHeaderCollection& extra_upgrade_headers = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<WebSocketStream>>
  async_upgrade_tcp_stream(
      TcpStream established_tcp,
      std::string_view host_header,
      std::string_view request_path,
      const HttpHeaderCollection& extra_upgrade_headers = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto pending = begin_async_upgrade_tcp_stream(
        std::move(established_tcp), host_header, request_path, extra_upgrade_headers, deadline);
    return complete_async_connect(std::move(pending), false, executor, deadline);
  }

  [[nodiscard]] bool is_open() const noexcept { return ws_handle_.is_valid(); }
  [[nodiscard]] explicit operator bool() const noexcept { return is_open(); }
  [[nodiscard]] bool is_tls_encrypted() const noexcept { return is_tls_; }
  [[nodiscard]] system::BorrowedHandle wait_handle() const noexcept { return ws_handle_.borrow(); }
  [[nodiscard]] system::BorrowedHandle handle() const noexcept { return ws_handle_.borrow(); }

  // Returns unread payload bytes remaining in a partially-read inbound frame (`0` when aligned at
  // the next wire frame header boundary).
  [[nodiscard]] std::uint64_t pending_frame_payload_bytes() const noexcept;

  // --- Framed & Chunked-Payload WebSocket Read / Send (`Text`, `Binary`, `Ping`, `Pong`, `Close`) ---

  // Reads the next WebSocket frame header and up to `out_payload_buffer.size()` payload bytes.
  // If the inbound frame payload is larger than `out_payload_buffer.size()`, fills
  // `out_payload_buffer` without truncating or desynchronizing the stream and sets
  // `frame_payload_complete = false` (`remaining_frame_payload_bytes > 0`), allowing the caller to
  // stream the remainder via `read_frame_payload_chunk(...)` or `discard_remaining_frame_payload()`.
  // Fails with `StatusCode::InvalidState` if called while unread bytes from the previous frame are
  // still pending (`pending_frame_payload_bytes() > 0`).
  [[nodiscard]] foundation::Expected<WebSocketReceivedFrame> read_frame(
      std::span<std::uint8_t> out_payload_buffer,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<WebSocketReceivedFrame>> async_read_frame(
      std::span<std::uint8_t> out_payload_buffer,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Streams the next bounded payload slice of an active partially-consumed inbound frame
  // (`0` returned when `pending_frame_payload_bytes() == 0` and the current frame payload is done).
  [[nodiscard]] foundation::Expected<std::size_t> read_frame_payload_chunk(
      std::span<std::uint8_t> out_payload_chunk,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] coroutines::Task<foundation::Expected<std::size_t>> async_read_frame_payload_chunk(
      std::span<std::uint8_t> out_payload_chunk,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Drains and discards any unread payload bytes of the current inbound frame in bounded scratch
  // reads to keep wire framing synchronized when skipping an unwanted message.
  [[nodiscard]] foundation::Status discard_remaining_frame_payload(
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  [[nodiscard]] foundation::Status send_frame(
      WebSocketOpcode opcode,
      std::span<const std::uint8_t> payload,
      bool final_fragment = true,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] coroutines::Task<foundation::Status> async_send_frame(
      WebSocketOpcode opcode,
      std::span<const std::uint8_t> payload,
      bool final_fragment = true,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept;

  [[nodiscard]] foundation::Status send_text(
      std::string_view utf8_message,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    const auto raw = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(utf8_message.data()), utf8_message.size()};
    return send_frame(WebSocketOpcode::Text, raw, true, deadline);
  }

  // Note: `utf8_message` follows caller-pinned async write buffer semantics (must outlive `co_await`).
  [[nodiscard]] coroutines::Task<foundation::Status> async_send_text(
      std::string_view utf8_message,
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    const auto raw = std::span<const std::uint8_t>{
        reinterpret_cast<const std::uint8_t*>(utf8_message.data()), utf8_message.size()};
    return async_send_frame(WebSocketOpcode::Text, raw, true, executor, deadline);
  }

  [[nodiscard]] foundation::Status send_binary(
      std::span<const std::uint8_t> binary_payload,
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    return send_frame(WebSocketOpcode::Binary, binary_payload, true, deadline);
  }

  [[nodiscard]] foundation::Status send_ping(
      std::span<const std::uint8_t> ping_payload = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    return send_frame(WebSocketOpcode::Ping, ping_payload, true, deadline);
  }

  [[nodiscard]] foundation::Status send_pong(
      std::span<const std::uint8_t> pong_payload = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) const noexcept {
    return send_frame(WebSocketOpcode::Pong, pong_payload, true, deadline);
  }

  // Performs a clean RFC 6455 §7.1.2 `Close` frame handshake followed by TLS `close_notify` (when
  // `is_tls_encrypted()`) or TCP `FIN`.
  [[nodiscard]] foundation::Status close_gracefully(
      WebSocketCloseStatus status = WebSocketCloseStatus::NormalClosure,
      std::string_view optional_reason = {},
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept;

  // Non-coroutine thin wrapper eagerly packing `status` + `optional_reason` (`<= 123` UTF-8 bytes)
  // before suspension so `optional_reason` never dangles across lazy `Task` scheduling.
  [[nodiscard]] coroutines::Task<foundation::Status> async_close_gracefully(
      WebSocketCloseStatus status = WebSocketCloseStatus::NormalClosure,
      std::string_view optional_reason = {},
      coroutines::IAsyncExecutor* executor = nullptr,
      foundation::Deadline deadline = foundation::Deadline::infinite()) noexcept {
    auto pending = begin_async_close_gracefully(status, optional_reason, deadline);
    return complete_async_close_gracefully(std::move(pending), executor, deadline);
  }

 private:
  [[nodiscard]] static foundation::Expected<system::DescriptorHandle> begin_async_connect(
      std::string_view wss_or_ws_url,
      const TlsConfiguration& tls_configuration,
      const HttpHeaderCollection& extra_upgrade_headers,
      foundation::Deadline deadline) noexcept;

  [[nodiscard]] static foundation::Expected<system::DescriptorHandle>
  begin_async_upgrade_tls_stream(TlsStream established_tls,
                                 std::string_view host_header,
                                 std::string_view request_path,
                                 const HttpHeaderCollection& extra_upgrade_headers,
                                 foundation::Deadline deadline) noexcept;

  [[nodiscard]] static foundation::Expected<system::DescriptorHandle>
  begin_async_upgrade_tcp_stream(TcpStream established_tcp,
                                 std::string_view host_header,
                                 std::string_view request_path,
                                 const HttpHeaderCollection& extra_upgrade_headers,
                                 foundation::Deadline deadline) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Expected<WebSocketStream>>
  complete_async_connect(foundation::Expected<system::DescriptorHandle> pending_ws,
                         bool encrypted_tls,
                         coroutines::IAsyncExecutor* executor,
                         foundation::Deadline deadline) noexcept;

  [[nodiscard]] foundation::Expected<system::DescriptorHandle> begin_async_close_gracefully(
      WebSocketCloseStatus status,
      std::string_view optional_reason,
      foundation::Deadline deadline) noexcept;

  [[nodiscard]] static coroutines::Task<foundation::Status> complete_async_close_gracefully(
      foundation::Expected<system::DescriptorHandle> pending_close,
      coroutines::IAsyncExecutor* executor,
      foundation::Deadline deadline) noexcept;

  system::DescriptorHandle ws_handle_{};
  bool is_tls_{true};
};

static_assert([]() constexpr {
  std::array<std::uint8_t, 14U> hdr{};
  std::size_t len = 0U;
  return WebSocketWireCodec::encode_client_frame_header(
             WebSocketOpcode::Text, true, 42ULL, {1U, 2U, 3U, 4U}, hdr, len)
             .is_ok() &&
         len == 6U && hdr[0] == 0x81U && hdr[1] == (0x80U | 42U);
}());

static_assert([]() constexpr {
  std::array<std::uint8_t, 14U> hdr{};
  std::size_t len = 0U;
  // Control frames > 125 bytes are forbidden by RFC 6455 §5.5!
  return WebSocketWireCodec::encode_client_frame_header(
             WebSocketOpcode::Ping, true, 200ULL, {1U, 2U, 3U, 4U}, hdr, len)
             .code() == foundation::StatusCode::ProtocolError;
}());

static_assert([]() constexpr {
  // Valid unmasked server-to-client 16-bit extended Binary frame (payload = 512 bytes).
  const std::array<std::uint8_t, 4U> kValidServerBinary{0x82U, 126U, 0x02U, 0x00U};
  WebSocketDecodedHeader decoded{};
  if (!WebSocketWireCodec::decode_frame_header(kValidServerBinary, decoded).is_ok() ||
      decoded.opcode != WebSocketOpcode::Binary || !decoded.final_fragment || decoded.masked ||
      decoded.header_bytes != 4U || decoded.payload_length != 512ULL) {
    return false;
  }

  // Server-to-client masked frame MUST be rejected with ProtocolError!
  const std::array<std::uint8_t, 6U> kIllegalMaskedServer{0x81U, 0x82U, 1U, 2U, 3U, 4U};
  NetworkingError reason = NetworkingError::DnsNxDomain;
  if (WebSocketWireCodec::decode_frame_header(kIllegalMaskedServer, decoded, false, &reason)
              .code() != foundation::StatusCode::ProtocolError ||
      reason != NetworkingError::WebSocketServerFrameMasked) {
    return false;
  }

  // Non-zero RSV1 bit MUST be rejected!
  const std::array<std::uint8_t, 2U> kIllegalRsv{0xC1U, 0x05U};
  if (WebSocketWireCodec::decode_frame_header(kIllegalRsv, decoded, false, &reason).code() !=
          foundation::StatusCode::ProtocolError ||
      reason != NetworkingError::WebSocketReservedBitsNonZero) {
    return false;
  }

  // Fragmented Ping control frame (FIN == 0) MUST be rejected!
  const std::array<std::uint8_t, 2U> kFragmentedPing{0x09U, 0x04U};
  if (WebSocketWireCodec::decode_frame_header(kFragmentedPing, decoded, false, &reason).code() !=
          foundation::StatusCode::ProtocolError ||
      reason != NetworkingError::WebSocketControlFrameInvalid) {
    return false;
  }

  // Close frame with forbidden wire status code 1006 (Abnormal Closure) MUST be rejected!
  const std::array<std::uint8_t, 4U> kBadClose1006{0x88U, 0x02U, 0x03U, 0xEEU};
  if (WebSocketWireCodec::decode_frame_header(kBadClose1006, decoded, false, &reason).code() !=
          foundation::StatusCode::ProtocolError ||
      reason != NetworkingError::WebSocketInvalidCloseCode) {
    return false;
  }

  // Valid Close frame with status code 1000 (NormalClosure).
  const std::array<std::uint8_t, 4U> kOkClose1000{0x88U, 0x02U, 0x03U, 0xE8U};
  return WebSocketWireCodec::decode_frame_header(kOkClose1000, decoded).is_ok() &&
         decoded.has_close_status &&
         decoded.close_status == WebSocketCloseStatus::NormalClosure;
}());

}  // namespace gbx::api::networking
