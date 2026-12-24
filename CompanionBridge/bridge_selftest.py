#!/usr/bin/env python3
"""M3-03 stateless reference handler, golden vectors, and self-test."""

from __future__ import annotations

import bridge_framing as bf


class BridgeHandler:
    """Stateless reference request dispatcher preserved for M3-03 unit verification."""

    def handle_frame(self, raw_frame: bytes) -> bytes:
        frame = bf.decode_frame(raw_frame)
        if frame.msg_type == bf.MessageType.HELLO:
            return bf.encode_frame(bf.MessageType.HELLO_ACK, frame.seq_id, bf.BRIDGE_HELLO_BANNER)
        if frame.msg_type == bf.MessageType.PING:
            return bf.encode_frame(bf.MessageType.PONG, frame.seq_id, frame.payload)
        if frame.msg_type == bf.MessageType.OUTBOX_PUSH:
            return bf.encode_frame(bf.MessageType.OUTBOX_ACK, frame.seq_id, frame.payload[:8])
        raise bf.FrameCodecError(f"unsupported request type: {frame.msg_type}")


def build_golden_vectors() -> dict[str, str]:
    ping_frame = bf.encode_frame(bf.MessageType.PING, 42, b"gbx-ping")
    tg = bf.TelegramDigest(1001, 2002, 1735000000, 1, "Alice", "Привет, Gearbox6!")
    tg_payload = bf.encode_telegram_digest(tg)
    return {
        "ping_frame_hex": ping_frame.hex(),
        "telegram_payload_hex": tg_payload.hex(),
        "telegram_frame_hex": bf.encode_frame(bf.MessageType.TELEGRAM_DIGEST, 7, tg_payload).hex(),
    }


def run_selftest() -> int:
    v = build_golden_vectors()
    assert bf.decode_frame(bytes.fromhex(v["ping_frame_hex"])) == bf.BridgeFrame(bf.MessageType.PING, 42, b"gbx-ping")
    tg_frame = bf.decode_frame(bytes.fromhex(v["telegram_frame_hex"]))
    assert tg_frame.msg_type == bf.MessageType.TELEGRAM_DIGEST and tg_frame.seq_id == 7
    assert bf.decode_telegram_digest(tg_frame.payload).preview == "Привет, Gearbox6!"
    mail = bf.MailDigest(1, 99, 1735000001, 5, "ops@example.org", "Sync", "Hello")
    assert bf.decode_mail_digest(bf.encode_mail_digest(mail)) == mail
    rss = bf.RssItem(4, 12, 1735000002, 3, "Title", "https://example.org", "Summary")
    assert bf.decode_rss_item(bf.encode_rss_item(rss)) == rss
    ai = bf.AiChunk(77, 2, True, "ok")
    assert bf.decode_ai_chunk(bf.encode_ai_chunk(ai)) == ai
    bk = bf.BackupChunk(55, 0, 2, 1024, b"\xde\xad\xbe\xef")
    assert bf.decode_backup_chunk(bf.encode_backup_chunk(bk)) == bk
    pong = bf.decode_frame(BridgeHandler().handle_frame(bytes.fromhex(v["ping_frame_hex"])))
    assert pong.msg_type == bf.MessageType.PONG and pong.seq_id == 42 and pong.payload == b"gbx-ping"
    assert bf.verify_auth_token(None, "x") is False and bf.verify_auth_token("", "") is False
    assert bf.verify_auth_token("tok", "tok") is True and bf.verify_auth_token("tok", "bad") is False
    print("GEARBOX_BRIDGE SELFTEST OK")
    return 0
