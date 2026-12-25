#!/usr/bin/env python3
"""End-to-end TLS 1.3 verification suite for CompanionBridge (Wave D slice D4a)."""

from __future__ import annotations

import asyncio
import json
from pathlib import Path
import ssl
import struct
import subprocess
import sys
import tempfile
import unittest

_BRIDGE_DIR = str(Path(__file__).resolve().parent)
if _BRIDGE_DIR not in sys.path:
    sys.path.insert(0, _BRIDGE_DIR)

from ai_proxy import AiProxyService
from backup_store import BackupIntegrityError, BackupStore, encrypt_envelope, load_backup_key_from_env
from bridge_framing import (
    BRIDGE_HELLO_BANNER,
    AiChunk,
    BackupChunk,
    MessageType,
    decode_ai_chunk,
    decode_telegram_digest,
    encode_ai_chunk,
    encode_backup_chunk,
    read_frame,
    write_frame,
)
from cbor_codec import CborError, dumps as cbor_dumps, loads as cbor_loads
from gearbox_bridge import BridgeServerConfig, CompanionBridgeServer, run_selftest
from media_transcoder import transcode_to_rgb565
import io

try:
    from PIL import Image
    HAVE_PIL = True
except ImportError:
    HAVE_PIL = False


def _generate_self_signed_cert(cert_path: Path, key_path: Path) -> None:
    subprocess.run(
        [
            "openssl",
            "req",
            "-x509",
            "-newkey",
            "rsa:2048",
            "-nodes",
            "-keyout",
            str(key_path),
            "-out",
            str(cert_path),
            "-days",
            "1",
            "-subj",
            "/CN=127.0.0.1",
            "-addext",
            "subjectAltName=IP:127.0.0.1",
        ],
        check=True,
        capture_output=True,
    )


def _client_ssl_ctx(cert_path: Path) -> ssl.SSLContext:
    ctx = ssl.create_default_context(ssl.Purpose.SERVER_AUTH, cafile=str(cert_path))
    ctx.minimum_version = ssl.TLSVersion.TLSv1_3
    return ctx


def _make_quadrant_ppm_p6(width: int = 640, height: int = 480) -> bytes:
    header = f"P6\n{width} {height}\n255\n".encode("ascii")
    buf = bytearray(width * height * 3)
    for y in range(height):
        top = y < height // 2
        for x in range(width):
            left = x < width // 2
            idx = (y * width + x) * 3
            if top and left:
                buf[idx : idx + 3] = b"\xff\x00\x00"  # Red
            elif top:
                buf[idx : idx + 3] = b"\x00\xff\x00"  # Green
            elif left:
                buf[idx : idx + 3] = b"\x00\x00\xff"  # Blue
            else:
                buf[idx : idx + 3] = b"\xff\xff\xff"  # White
    return header + bytes(buf)


def _make_solid_bmp24(width: int, height: int, rgb: tuple[int, int, int]) -> bytes:
    row_stride = (width * 3 + 3) & ~3
    pixel_bytes = bytearray()
    bgr = bytes((rgb[2], rgb[1], rgb[0]))
    pad = bytes(row_stride - width * 3)
    for _ in range(height):
        pixel_bytes.extend(bgr * width + pad)
    file_size = 54 + len(pixel_bytes)
    header = struct.pack("<2sIHHI", b"BM", file_size, 0, 0, 54)
    dib = struct.pack("<IiiHHIIiiII", 40, width, height, 1, 24, 0, len(pixel_bytes), 2835, 2835, 0, 0)
    return header + dib + bytes(pixel_bytes)


class CompanionBridgeE2ETest(unittest.TestCase):
    def test_selftest_wire_compat(self) -> None:
        self.assertEqual(run_selftest(), 0)

    def test_media_transcode_ppm_and_bmp(self) -> None:
        ppm = _make_quadrant_ppm_p6(640, 480)
        out = transcode_to_rgb565(ppm, mode="box")
        self.assertEqual((out.width, out.height), (320, 240))
        self.assertEqual(out.source_format, "ppm-p6")
        self.assertEqual(len(out.rgb565_le), 320 * 240 * 2)

        def px(x: int, y: int) -> int:
            return struct.unpack_from("<H", out.rgb565_le, (y * out.width + x) * 2)[0]

        self.assertEqual(px(20, 20), 0xF800)    # Pure red
        self.assertEqual(px(300, 20), 0x07E0)   # Pure green
        self.assertEqual(px(20, 220), 0x001F)   # Pure blue
        self.assertEqual(px(300, 220), 0xFFFF)  # Pure white

        # Aspect-ratio preservation on wide 640x240 input
        bmp = _make_solid_bmp24(640, 240, (255, 0, 0))
        wide = transcode_to_rgb565(bmp, mode="nearest")
        self.assertEqual((wide.width, wide.height), (320, 120))
        self.assertEqual(wide.source_format, "bmp24")
        self.assertEqual(struct.unpack_from("<H", wide.rgb565_le, 0)[0], 0xF800)

        # P3 ASCII PPM check
        p3 = b"P3\n# comment\n2 2\n255\n255 0 0  0 255 0\n0 0 255  255 255 255\n"
        out_p3 = transcode_to_rgb565(p3)
        self.assertEqual((out_p3.width, out_p3.height), (2, 2))
        self.assertEqual(struct.unpack_from("<H", out_p3.rgb565_le, 0)[0], 0xF800)

    @unittest.skipUnless(HAVE_PIL, "Pillow (PIL) not installed in this Python interpreter")
    def test_media_transcode_pillow_jpeg_and_png(self) -> None:
        img = Image.new("RGB", (640, 320), (255, 0, 0))
        for fmt, expected in (("JPEG", "jpeg"), ("PNG", "png")):
            buf = io.BytesIO()
            img.save(buf, format=fmt)
            out = transcode_to_rgb565(buf.getvalue(), source_format="auto")
            self.assertEqual((out.width, out.height), (320, 160))
            self.assertEqual(out.source_format, expected)
            self.assertEqual(len(out.rgb565_le), 320 * 160 * 2)
            px = struct.unpack_from("<H", out.rgb565_le, (80 * 320 + 160) * 2)[0]
            self.assertGreater(px >> 11, 28)

    def test_cbor_codec_roundtrip_and_rejection(self) -> None:
        sample = {"token": "abc", "n": 42, "neg": -7, "b": b"\x01\x02", "ok": True, "no": False, "nil": None, "arr": [1, "Привет"]}
        encoded = cbor_dumps(sample)
        self.assertEqual(cbor_loads(encoded), sample)
        # Canonical bytewise key ordering independent of insertion order
        self.assertEqual(cbor_dumps({"bb": 1, "a": 2}), cbor_dumps({"a": 2, "bb": 1}))
        for bad in (b"", encoded + b"\x00", b"\xbf\xff", b"\x7f\xff", b"\x61\xff", b"\x1c", b"\x18"):
            with self.assertRaises(CborError):
                cbor_loads(bad)
        deep: object = 0
        for _ in range(18):
            deep = [deep]
        with self.assertRaises(CborError):
            cbor_dumps(deep)

    def test_backup_dedup_tamper_and_restore(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            key = b"k" * 32
            store = BackupStore(tmp, master_key=key, chunk_size=256)
            payload_v1 = bytes((i * 37 + (i >> 8) * 13) & 0xFF for i in range(1024))  # 4 distinct chunks

            res1 = store.upload_snapshot(1, payload_v1)
            self.assertEqual(res1.total_chunks, 4)
            self.assertEqual(res1.uploaded_chunks, 4)
            self.assertEqual(res1.reused_chunks, 0)

            # Second identical upload transfers 0 new chunks
            res2 = store.upload_snapshot(2, payload_v1)
            self.assertEqual(res2.total_chunks, 4)
            self.assertEqual(res2.uploaded_chunks, 0)
            self.assertEqual(res2.reused_chunks, 4)

            # Modify only 1 chunk -> 1 uploaded, 3 reused
            payload_v3 = payload_v1[:512] + bytes([0xAA] * 256) + payload_v1[768:]
            res3 = store.upload_snapshot(3, payload_v3)
            self.assertEqual(res3.uploaded_chunks, 1)
            self.assertEqual(res3.reused_chunks, 3)

            # Byte-exact restores
            self.assertEqual(store.restore_snapshot(1), payload_v1)
            self.assertEqual(store.restore_snapshot(3), payload_v3)

            # Tamper a stored encrypted chunk on disk -> must raise BackupIntegrityError
            manifest = store.read_manifest(1)
            chunk_file = store.chunk_path(manifest.chunk_hashes[0])
            raw = bytearray(chunk_file.read_bytes())
            raw[-1] ^= 0xFF
            chunk_file.write_bytes(bytes(raw))
            with self.assertRaises(BackupIntegrityError):
                store.restore_snapshot(1)

    def test_tls13_server_end_to_end(self) -> None:
        asyncio.run(self._run_tls13_scenarios())

    async def _run_tls13_scenarios(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            cert_path = tmp_path / "server.crt"
            key_path = tmp_path / "server.key"
            _generate_self_signed_cert(cert_path, key_path)

            backup_key = load_backup_key_from_env()
            store = BackupStore(tmp_path / "backups", master_key=backup_key, chunk_size=256)
            ai_proxy = AiProxyService(max_tokens_per_session=12)
            cfg = BridgeServerConfig(
                host="127.0.0.1",
                port=0,
                cert_path=str(cert_path),
                key_path=str(key_path),
                auth_token="secret-gbx-token",
                data_dir=str(tmp_path / "backups"),
                max_ai_tokens=12,
            )
            server = CompanionBridgeServer(cfg, ai_proxy=ai_proxy, backup_store=store)
            await server.start()
            client_ctx = _client_ssl_ctx(cert_path)
            try:
                # 1. Bad token rejection & TLS 1.3 version assertion
                r, w = await asyncio.open_connection("127.0.0.1", server.bound_port, ssl=client_ctx)
                ssl_obj = w.get_extra_info("ssl_object")
                self.assertEqual(ssl_obj.version(), "TLSv1.3")
                await write_frame(w, MessageType.HELLO, 1, b"wrong-token")
                resp = await read_frame(r)
                self.assertEqual(json.loads(resp.payload)["error"], "auth_failed")
                w.close()
                await w.wait_closed()

                # 2. Unauthenticated command rejected
                r, w = await asyncio.open_connection("127.0.0.1", server.bound_port, ssl=client_ctx)
                await write_frame(w, MessageType.PING, 1, b"hi")
                resp = await read_frame(r)
                self.assertEqual(json.loads(resp.payload)["error"], "unauthenticated")
                w.close()
                await w.wait_closed()

                # 3. Authenticated full service session
                r, w = await asyncio.open_connection("127.0.0.1", server.bound_port, ssl=client_ctx)
                await write_frame(w, MessageType.HELLO, 1, b"secret-gbx-token")
                ack = await read_frame(r)
                self.assertEqual(ack.msg_type, MessageType.HELLO_ACK)
                self.assertEqual(ack.payload, BRIDGE_HELLO_BANNER)

                # Ping / Pong
                await write_frame(w, MessageType.PING, 2, b"gbx-ping")
                pong = await read_frame(r)
                self.assertEqual(pong.msg_type, MessageType.PONG)
                self.assertEqual(pong.payload, b"gbx-ping")

                # Replay rejection: duplicate seq_id=2 and stale seq_id=1
                await write_frame(w, MessageType.PING, 2, b"dup")
                dup_ack = await read_frame(r)
                self.assertEqual(json.loads(dup_ack.payload)["error"], "replay_rejected")

                await write_frame(w, MessageType.PING, 1, b"stale")
                stale_ack = await read_frame(r)
                self.assertEqual(json.loads(stale_ack.payload)["error"], "replay_rejected")

                # Telegram digest pull
                await write_frame(w, MessageType.TELEGRAM_DIGEST, 3, b"")
                digests = []
                while True:
                    f = await read_frame(r)
                    if f.msg_type == MessageType.OUTBOX_ACK:
                        self.assertTrue(json.loads(f.payload)["ok"])
                        break
                    self.assertEqual(f.msg_type, MessageType.TELEGRAM_DIGEST)
                    digests.append(decode_telegram_digest(f.payload))
                self.assertGreaterEqual(len(digests), 3)
                self.assertEqual(digests[1].preview, "Привет, Gearbox6!")

                # Telegram outbox send & receipt ack
                send_req = json.dumps({"op": "tg_send", "dialog_id": 1001, "text": "Copy that", "client_msg_id": "c-1"})
                await write_frame(w, MessageType.OUTBOX_PUSH, 4, send_req.encode("utf-8"))
                send_ack = json.loads((await read_frame(r)).payload)
                self.assertTrue(send_ack["ok"])
                self.assertEqual(send_ack["receipt"]["client_msg_id"], "c-1")

                # Telegram media preview transcode check over TLS
                media_req = json.dumps({"op": "tg_media_preview", "dialog_id": 1001, "message_id": 2})
                await write_frame(w, MessageType.OUTBOX_PUSH, 5, media_req.encode("utf-8"))
                media_ack = json.loads((await read_frame(r)).payload)
                self.assertTrue(media_ack["ok"])
                self.assertEqual(media_ack["byte_len"], media_ack["width"] * media_ack["height"] * 2)

                # AI streaming chunk assembly
                ai_req = encode_ai_chunk(AiChunk(77, 0, True, "status check"))
                await write_frame(w, MessageType.AI_CHUNK, 6, ai_req)
                ai_tokens: list[str] = []
                while True:
                    f = await read_frame(r)
                    self.assertEqual(f.msg_type, MessageType.AI_CHUNK)
                    chunk = decode_ai_chunk(f.payload)
                    ai_tokens.append(chunk.token_text)
                    if chunk.is_final:
                        break
                self.assertIn("Gearbox6", "".join(ai_tokens))

                # Second AI call exceeds 12-token session budget -> rejected
                ai_req2 = encode_ai_chunk(AiChunk(78, 0, True, "one two three four five six seven"))
                await write_frame(w, MessageType.AI_CHUNK, 7, ai_req2)
                err_ack = json.loads((await read_frame(r)).payload)
                self.assertFalse(err_ack["ok"])
                self.assertEqual(err_ack["error"], "token_budget_exceeded")

                # Wire-level encrypted backup upload (2 chunks -> dedup second time)
                b1 = b"A" * 256
                b2 = b"B" * 256
                e1 = encrypt_envelope(backup_key, b1)
                e2 = encrypt_envelope(backup_key, b2)
                await write_frame(w, MessageType.BACKUP_CHUNK, 8, encode_backup_chunk(BackupChunk(42, 0, 2, len(b1), e1)))
                ack1 = json.loads((await read_frame(r)).payload)
                self.assertTrue(ack1["ok"] and ack1["stored_new"] and not ack1["completed"])
                await write_frame(w, MessageType.BACKUP_CHUNK, 9, encode_backup_chunk(BackupChunk(42, 1, 2, len(b2), e2)))
                ack2 = json.loads((await read_frame(r)).payload)
                self.assertTrue(ack2["ok"] and ack2["stored_new"] and ack2["completed"])
                self.assertEqual(store.restore_snapshot(42), b1 + b2)

                # Duplicate chunk upload reports stored_new=False
                await write_frame(w, MessageType.BACKUP_CHUNK, 10, encode_backup_chunk(BackupChunk(43, 0, 1, len(b1), e1)))
                ack3 = json.loads((await read_frame(r)).payload)
                self.assertTrue(ack3["ok"] and not ack3["stored_new"] and ack3["completed"])

                # Tampered wire chunk envelope is rejected
                bad_env = bytearray(e1)
                bad_env[-1] ^= 0x01
                await write_frame(w, MessageType.BACKUP_CHUNK, 11, encode_backup_chunk(BackupChunk(44, 0, 1, len(b1), bytes(bad_env))))
                bad_ack = json.loads((await read_frame(r)).payload)
                self.assertFalse(bad_ack["ok"])
                self.assertEqual(bad_ack["error"], "backup_rejected")

                # CBOR control requests over TLS 1.3 (backup_list_snapshots, tg_list_folders, malformed CBOR)
                await write_frame(w, MessageType.OUTBOX_PUSH, 12, cbor_dumps({"op": "backup_list_snapshots"}))
                snap_ack = cbor_loads((await read_frame(r)).payload)
                self.assertTrue(snap_ack["ok"] and snap_ack["op"] == "backup_list_snapshots")
                await write_frame(w, MessageType.OUTBOX_PUSH, 13, cbor_dumps({"op": "tg_list_folders"}))
                fold_ack = cbor_loads((await read_frame(r)).payload)
                self.assertTrue(fold_ack["ok"] and isinstance(fold_ack["folders"], list))
                await write_frame(w, MessageType.OUTBOX_PUSH, 14, b"\xbf\xff")
                bad_cbor = cbor_loads((await read_frame(r)).payload)
                self.assertFalse(bad_cbor["ok"])

                w.close()
                await w.wait_closed()
            finally:
                await server.stop()


if __name__ == "__main__":
    unittest.main(verbosity=2)
