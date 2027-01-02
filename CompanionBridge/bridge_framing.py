#!/usr/bin/env python3
"""Binary framing, payload codecs, auth, and replay guard for gearbox-bridge.

Matches Api/Companion/src/{BridgeFrameCodec,BridgeMessageCodec}.cpp byte-for-byte
(little-endian framing + IEEE CRC-32 trailer).
"""

from __future__ import annotations

import asyncio
from dataclasses import dataclass
from enum import IntEnum
import hmac
import struct
import zlib

FRAME_MAGIC = 0x58425247  # "GRBX" little-endian
FRAME_VERSION = 1
HEADER_STRUCT = struct.Struct("<IHHII")
TRAILER_STRUCT = struct.Struct("<I")
MIN_FRAME_BYTES = HEADER_STRUCT.size + TRAILER_STRUCT.size
MAX_PAYLOAD_BYTES = 4096
BRIDGE_HELLO_BANNER = b"GBX-BRIDGE-V1"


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


class AuthError(PermissionError):
    """Raised when a client presents an invalid auth token or is unauthenticated."""


class ReplayError(ValueError):
    """Raised when a frame sequence ID is duplicated or stale."""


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
    return body + TRAILER_STRUCT.pack(zlib.crc32(body) & 0xFFFFFFFF)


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
    return BridgeFrame(MessageType(raw_type), seq_id, bytes(data[HEADER_STRUCT.size : HEADER_STRUCT.size + payload_len]))


def encode_telegram_digest(msg: TelegramDigest) -> bytes:
    return (
        struct.pack("<QQQB", msg.dialog_id & 0xFFFFFFFFFFFFFFFF, msg.message_id, msg.timestamp_utc_sec, msg.flags & 0xFF)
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
    return struct.pack("<QIB", msg.request_id, msg.chunk_index, 1 if msg.is_final else 0) + _write_lp_str(msg.token_text)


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


def verify_auth_token(expected_token: str | None, presented_token: str | bytes) -> bool:
    """Constant-time bearer token verification (fail-closed when unset)."""
    if not expected_token:
        return False
    presented_bytes = presented_token.encode("utf-8") if isinstance(presented_token, str) else presented_token
    return hmac.compare_digest(expected_token.encode("utf-8"), presented_bytes)


class ReplayWindowGuard:
    """Monotonic sliding-window replay guard for uint32 frame sequence IDs."""

    def __init__(self, window_size: int = 64, strict_monotonic: bool = True) -> None:
        if window_size < 1 or window_size > 4096:
            raise ValueError("window_size must be in [1, 4096]")
        self._window_size = window_size
        self._strict_monotonic = strict_monotonic
        self._max_seq: int | None = None
        self._seen_bitmap = 0

    @property
    def max_seq(self) -> int | None:
        return self._max_seq

    def accept(self, seq_id: int) -> None:
        seq = seq_id & 0xFFFFFFFF
        if self._max_seq is None:
            self._max_seq, self._seen_bitmap = seq, 1
            return
        if seq > self._max_seq:
            delta = seq - self._max_seq
            self._seen_bitmap = 1 if delta >= self._window_size else (
                ((self._seen_bitmap << delta) | 1) & ((1 << self._window_size) - 1)
            )
            self._max_seq = seq
            return
        delta = self._max_seq - seq
        if delta == 0:
            raise ReplayError(f"duplicate seq_id: {seq}")
        if self._strict_monotonic or delta >= self._window_size:
            raise ReplayError(f"stale seq_id: {seq} (max={self._max_seq})")
        if (self._seen_bitmap >> delta) & 1:
            raise ReplayError(f"duplicate seq_id in window: {seq}")
        self._seen_bitmap |= 1 << delta


async def read_frame(reader: asyncio.StreamReader) -> BridgeFrame:
    """Read and decode exactly one binary frame from an asyncio stream."""
    header = await reader.readexactly(HEADER_STRUCT.size)
    magic, version, raw_type, _seq_id, payload_len = HEADER_STRUCT.unpack(header)
    if magic != FRAME_MAGIC or version != FRAME_VERSION or raw_type not in _VALID_TYPES:
        raise FrameCodecError(f"invalid frame header: magic=0x{magic:08x} ver={version} type={raw_type}")
    if payload_len > MAX_PAYLOAD_BYTES:
        raise FrameCodecError(f"payload_len exceeds limit: {payload_len}")
    rest = await reader.readexactly(payload_len + TRAILER_STRUCT.size)
    return decode_frame(header + rest)


async def write_frame(writer: asyncio.StreamWriter, msg_type: MessageType, seq_id: int, payload: bytes = b"") -> None:
    """Encode and flush one binary frame to an asyncio stream."""
    writer.write(encode_frame(msg_type, seq_id, payload))
    await writer.drain()
