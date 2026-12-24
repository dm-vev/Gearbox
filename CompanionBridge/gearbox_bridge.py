#!/usr/bin/env python3
"""Reference stdlib companion bridge (gearbox-bridge) for Gearbox6 OS (M3-03).

Matches Api/Companion/BridgeFrameCodec.{hpp,cpp} and BridgeMessageCodec.{hpp,cpp}
byte-for-byte (little-endian framing + IEEE CRC-32 trailer).
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
from enum import IntEnum
import json
import struct
import sys
import zlib

FRAME_MAGIC = 0x58425247  # "GRBX" little-endian
FRAME_VERSION = 1
HEADER_STRUCT = struct.Struct("<IHHII")
TRAILER_STRUCT = struct.Struct("<I")
MIN_FRAME_BYTES = HEADER_STRUCT.size + TRAILER_STRUCT.size
MAX_PAYLOAD_BYTES = 4096


class MessageType(IntEnum):
    HELLO = 1
    HELLO_ACK = 2
    PING = 3
    PONG = 4
    TELEGRAM_DIGEST = 10
    MAIL_DIGEST = 11
    RSS_ITEM = 12
    AI_CHUNK = 13
    BACKUP_CHUNK = 14
    OUTBOX_PUSH = 20
    OUTBOX_ACK = 21


_VALID_TYPES = {m.value for m in MessageType}


class FrameCodecError(ValueError):
    """Raised when a bridge frame violates length, header, or CRC rules."""


@dataclass(frozen=True)
class BridgeFrame:
    msg_type: MessageType
    seq_id: int
    payload: bytes


@dataclass(frozen=True)
class TelegramDigest:
    dialog_id: int
    message_id: int
    timestamp_utc_sec: int
    flags: int
    sender: str
    preview: str


@dataclass(frozen=True)
class MailDigest:
    account_id: int
    message_uid: int
    timestamp_utc_sec: int
    flags: int
    sender: str
    subject: str
    snippet: str


@dataclass(frozen=True)
class RssItem:
    feed_id: int
    article_id: int
    published_utc_sec: int
    read_minutes: int
    title: str
    url: str
    summary: str


@dataclass(frozen=True)
class AiChunk:
    request_id: int
    chunk_index: int
    is_final: bool
    token_text: str


@dataclass(frozen=True)
class BackupChunk:
    snapshot_id: int
    chunk_index: int
    total_chunks: int
    plaintext_bytes: int
    ciphertext: bytes


def _write_lp_str(text: str) -> bytes:
    raw = text.encode("utf-8")
    if len(raw) > 0xFFFF:
        raise FrameCodecError("string exceeds u16 length prefix")
    return struct.pack("<H", len(raw)) + raw


def _read_lp_str(data: bytes, offset: int) -> tuple[str, int]:
    if offset + 2 > len(data):
        raise FrameCodecError("truncated string length")
    (length,) = struct.unpack_from("<H", data, offset)
    offset += 2
    if offset + length > len(data):
        raise FrameCodecError("truncated string payload")
    return data[offset : offset + length].decode("utf-8"), offset + length


def encode_frame(msg_type: MessageType, seq_id: int, payload: bytes = b"") -> bytes:
    if int(msg_type) not in _VALID_TYPES:
        raise FrameCodecError(f"invalid msg_type: {msg_type}")
    if len(payload) > MAX_PAYLOAD_BYTES:
        raise FrameCodecError(f"payload too large: {len(payload)} > {MAX_PAYLOAD_BYTES}")
    header = HEADER_STRUCT.pack(FRAME_MAGIC, FRAME_VERSION, int(msg_type), seq_id & 0xFFFFFFFF, len(payload))
    body = header + payload
    crc = zlib.crc32(body) & 0xFFFFFFFF
    return body + TRAILER_STRUCT.pack(crc)


def decode_frame(data: bytes) -> BridgeFrame:
    if len(data) < MIN_FRAME_BYTES:
        raise FrameCodecError("frame smaller than minimum 20 bytes")
    magic, version, raw_type, seq_id, payload_len = HEADER_STRUCT.unpack_from(data, 0)
    if magic != FRAME_MAGIC:
        raise FrameCodecError(f"bad magic: 0x{magic:08x}")
    if version != FRAME_VERSION:
        raise FrameCodecError(f"unsupported version: {version}")
    if raw_type not in _VALID_TYPES:
        raise FrameCodecError(f"unknown msg_type: {raw_type}")
    if payload_len > MAX_PAYLOAD_BYTES:
        raise FrameCodecError(f"payload_len exceeds limit: {payload_len}")
    expected_len = HEADER_STRUCT.size + payload_len + TRAILER_STRUCT.size
    if len(data) != expected_len:
        raise FrameCodecError(f"length mismatch: got {len(data)}, expected {expected_len}")
    covered = data[:-4]
    (wire_crc,) = TRAILER_STRUCT.unpack_from(data, len(data) - 4)
    actual_crc = zlib.crc32(covered) & 0xFFFFFFFF
    if actual_crc != wire_crc:
        raise FrameCodecError(f"crc mismatch: got 0x{wire_crc:08x}, expected 0x{actual_crc:08x}")
    return BridgeFrame(
        msg_type=MessageType(raw_type),
        seq_id=seq_id,
        payload=bytes(data[HEADER_STRUCT.size : HEADER_STRUCT.size + payload_len]),
    )


def encode_telegram_digest(msg: TelegramDigest) -> bytes:
    return (
        struct.pack("<QQQB", msg.dialog_id, msg.message_id, msg.timestamp_utc_sec, msg.flags & 0xFF)
        + _write_lp_str(msg.sender)
        + _write_lp_str(msg.preview)
    )


def decode_telegram_digest(data: bytes) -> TelegramDigest:
    if len(data) < 25:
        raise FrameCodecError("truncated TelegramDigest")
    dialog_id, message_id, ts, flags = struct.unpack_from("<QQQB", data, 0)
    sender, off = _read_lp_str(data, 25)
    preview, off = _read_lp_str(data, off)
    if off != len(data):
        raise FrameCodecError("trailing bytes in TelegramDigest")
    return TelegramDigest(dialog_id, message_id, ts, flags, sender, preview)


def encode_mail_digest(msg: MailDigest) -> bytes:
    return (
        struct.pack("<QQQB", msg.account_id, msg.message_uid, msg.timestamp_utc_sec, msg.flags & 0xFF)
        + _write_lp_str(msg.sender)
        + _write_lp_str(msg.subject)
        + _write_lp_str(msg.snippet)
    )


def decode_mail_digest(data: bytes) -> MailDigest:
    if len(data) < 25:
        raise FrameCodecError("truncated MailDigest")
    account_id, message_uid, ts, flags = struct.unpack_from("<QQQB", data, 0)
    sender, off = _read_lp_str(data, 25)
    subject, off = _read_lp_str(data, off)
    snippet, off = _read_lp_str(data, off)
    if off != len(data):
        raise FrameCodecError("trailing bytes in MailDigest")
    return MailDigest(account_id, message_uid, ts, flags, sender.strip(), subject, snippet)


def encode_rss_item(msg: RssItem) -> bytes:
    return (
        struct.pack("<QQQH", msg.feed_id, msg.article_id, msg.published_utc_sec, msg.read_minutes & 0xFFFF)
        + _write_lp_str(msg.title)
        + _write_lp_str(msg.url)
        + _write_lp_str(msg.summary)
    )


def decode_rss_item(data: bytes) -> RssItem:
    if len(data) < 26:
        raise FrameCodecError("truncated RssItem")
    feed_id, article_id, published, read_minutes = struct.unpack_from("<QQQH", data, 0)
    title, off = _read_lp_str(data, 26)
    url, off = _read_lp_str(data, off)
    summary, off = _read_lp_str(data, off)
    if off != len(data):
        raise FrameCodecError("trailing bytes in RssItem")
    return RssItem(feed_id, article_id, published, read_minutes, title, url.strip(), summary)


def encode_ai_chunk(msg: AiChunk) -> bytes:
    return struct.pack("<QIB", msg.request_id, msg.chunk_index, 1 if msg.is_final else 0) + _write_lp_str(
        msg.token_text
    )


def decode_ai_chunk(data: bytes) -> AiChunk:
    if len(data) < 13:
        raise FrameCodecError("truncated AiChunk")
    request_id, chunk_index, raw_final = struct.unpack_from("<QIB", data, 0)
    if raw_final > 1:
        raise FrameCodecError("invalid is_final byte")
    token_text, off = _read_lp_str(data, 13)
    if off != len(data):
        raise FrameCodecError("trailing bytes in AiChunk")
    return AiChunk(request_id, chunk_index, raw_final == 1, token_text)


def encode_backup_chunk(msg: BackupChunk) -> bytes:
    if msg.total_chunks == 0 or msg.chunk_index >= msg.total_chunks:
        raise FrameCodecError("invalid chunk index bounds")
    if len(msg.ciphertext) > 2048:
        raise FrameCodecError("backup ciphertext too large")
    return (
        struct.pack("<QIIIH", msg.snapshot_id, msg.chunk_index, msg.total_chunks, msg.plaintext_bytes, len(msg.ciphertext))
        + msg.ciphertext
    )


def decode_backup_chunk(data: bytes) -> BackupChunk:
    if len(data) < 22:
        raise FrameCodecError("truncated BackupChunk")
    snapshot_id, chunk_index, total_chunks, plaintext_bytes, cipher_len = struct.unpack_from("<QIIIH", data, 0)
    if total_chunks == 0 or chunk_index >= total_chunks:
        raise FrameCodecError("invalid chunk index bounds")
    if 22 + cipher_len != len(data):
        raise FrameCodecError("BackupChunk ciphertext length mismatch")
    return BackupChunk(snapshot_id, chunk_index, total_chunks, plaintext_bytes, bytes(data[22:]))


class BridgeHandler:
    """Stateless reference request dispatcher for unit verification."""

    def handle_frame(self, raw_frame: bytes) -> bytes:
        frame = decode_frame(raw_frame)
        if frame.msg_type == MessageType.HELLO:
            return encode_frame(MessageType.HELLO_ACK, frame.seq_id, b"GBX-BRIDGE-V1")
        if frame.msg_type == MessageType.PING:
            return encode_frame(MessageType.PONG, frame.seq_id, frame.payload)
        if frame.msg_type == MessageType.OUTBOX_PUSH:
            return encode_frame(MessageType.OUTBOX_ACK, frame.seq_id, frame.payload[:8])
        raise FrameCodecError(f"unsupported request type: {frame.msg_type}")


def build_golden_vectors() -> dict[str, str]:
    ping_frame = encode_frame(MessageType.PING, 42, b"gbx-ping")
    tg = TelegramDigest(
        dialog_id=1001,
        message_id=2002,
        timestamp_utc_sec=1735000000,
        flags=1,
        sender="Alice",
        preview="Привет, Gearbox6!",
    )
    tg_payload = encode_telegram_digest(tg)
    tg_frame = encode_frame(MessageType.TELEGRAM_DIGEST, 7, tg_payload)
    return {
        "ping_frame_hex": ping_frame.hex(),
        "telegram_payload_hex": tg_payload.hex(),
        "telegram_frame_hex": tg_frame.hex(),
    }


def run_selftest() -> int:
    vectors = build_golden_vectors()
    ping = decode_frame(bytes.fromhex(vectors["ping_frame_hex"]))
    assert ping == BridgeFrame(MessageType.PING, 42, b"gbx-ping")

    tg_frame = decode_frame(bytes.fromhex(vectors["telegram_frame_hex"]))
    assert tg_frame.msg_type == MessageType.TELEGRAM_DIGEST and tg_frame.seq_id == 7
    tg = decode_telegram_digest(tg_frame.payload)
    assert tg.sender == "Alice" and tg.preview == "Привет, Gearbox6!"

    mail = MailDigest(1, 99, 1735000001, 5, "ops@example.org", "Sync", "Hello")
    assert decode_mail_digest(encode_mail_digest(mail)) == mail

    rss = RssItem(4, 12, 1735000002, 3, "Title", "https://example.org", "Summary")
    assert decode_rss_item(encode_rss_item(rss)) == rss

    ai = AiChunk(77, 2, True, "ok")
    assert decode_ai_chunk(encode_ai_chunk(ai)) == ai

    bk = BackupChunk(55, 0, 2, 1024, b"\xde\xad\xbe\xef")
    assert decode_backup_chunk(encode_backup_chunk(bk)) == bk

    handler = BridgeHandler()
    pong = decode_frame(handler.handle_frame(bytes.fromhex(vectors["ping_frame_hex"])))
    assert pong.msg_type == MessageType.PONG and pong.seq_id == 42 and pong.payload == b"gbx-ping"

    corrupted = bytearray(bytes.fromhex(vectors["ping_frame_hex"]))
    corrupted[-1] ^= 0x01
    try:
        decode_frame(bytes(corrupted))
        raise AssertionError("expected CRC failure")
    except FrameCodecError:
        pass

    print("GEARBOX_BRIDGE SELFTEST OK")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Gearbox6 companion bridge reference tool")
    parser.add_argument("--selftest", action="store_true", help="Run protocol self-tests")
    parser.add_argument("--emit-golden", action="store_true", help="Print golden vectors as JSON")
    parser.add_argument("--encode-frame", action="store_true", help="Encode a frame to hex")
    parser.add_argument("--decode-frame", action="store_true", help="Decode a hex frame to JSON")
    parser.add_argument("--msg-type", type=int, default=int(MessageType.PING))
    parser.add_argument("--seq-id", type=int, default=0)
    parser.add_argument("--payload-hex", type=str, default="")
    parser.add_argument("--frame-hex", type=str, default="")
    args = parser.parse_args(argv)

    if args.selftest:
        return run_selftest()
    if args.emit_golden:
        print(json.dumps(build_golden_vectors(), indent=2))
        return 0
    if args.encode_frame:
        frame = encode_frame(MessageType(args.msg_type), args.seq_id, bytes.fromhex(args.payload_hex))
        print(frame.hex())
        return 0
    if args.decode_frame:
        frame = decode_frame(bytes.fromhex(args.frame_hex))
        print(json.dumps({"msg_type": int(frame.msg_type), "seq_id": frame.seq_id, "payload_hex": frame.payload.hex()}))
        return 0
    parser.print_help()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
