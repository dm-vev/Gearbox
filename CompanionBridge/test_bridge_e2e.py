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

from ai_proxy import AiProxyService, MockAiProvider, UnavailableAiProvider, AiProxyError
from telegram_gateway import UnavailableTelegram, LoopbackTelegramGateway
from mail_relay import UnavailableMail
from backup_store import BackupIntegrityError, BackupStore, encrypt_envelope, load_backup_key_from_env
from bridge_framing import (
    BRIDGE_HELLO_BANNER,
    AiChunk,
    BackupChunk,
    MessageType,
    decode_ai_chunk,
    decode_mail_digest,
    decode_rss_item,
    decode_telegram_digest,
    encode_ai_chunk,
    encode_backup_chunk,
    encode_frame,
    read_frame,
    write_frame,
)
from cbor_codec import CborError, dumps as cbor_dumps, loads as cbor_loads
from gearbox_bridge import BridgeServerConfig, CompanionBridgeServer, run_selftest
from mail_relay import (
    FLAG_HAS_ATTACHMENT,
    ImapSmtpMailRelay,
    LoopbackMailRelay,
    html_to_plain_text,
    parse_rfc822_to_digest,
    validate_imap_folder,
)
from media_transcoder import transcode_to_rgb565
from rss_fetcher import (
    RssFetcherError,
    RssFetcherService,
    _SafeRedirectHandler,
    parse_feed_xml,
    validate_feed_url,
)
from telegram_gateway import BotApiTelegramGateway, MAX_MEDIA_BYTES
import io
import urllib.request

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
    def test_unavailable_providers(self) -> None:
        self.assertEqual(RssFetcherService().list_feeds(), [])
        with self.assertRaises(RuntimeError):
            UnavailableTelegram().send_message(42, "test")
        with self.assertRaises(RuntimeError):
            UnavailableMail().send_mail(1, "a@example.invalid", "test", "test")
        with self.assertRaises(AiProxyError):
            AiProxyService(provider=UnavailableAiProvider()).stream_completion("test", 1, "test")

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

    def test_stream_pages(self) -> None:
        from unittest.mock import patch
        from bridge_framing import TelegramDigest, RssItem
        from telegram_gateway import LoopbackTelegramGateway

        tg = LoopbackTelegramGateway(seed_default_data=False)
        for dialog, msg in ((1, 90), (2, 5), (3, 1)):
            tg.push_digest(TelegramDigest(dialog, msg, 1, 0, "Sender", "Hi"))
        first, after = tg.pull_page(0, 2)
        last, after = tg.pull_page(after, 2)
        self.assertEqual([d.message_id for d in first + last], [90, 5, 1])
        self.assertEqual(tg.pull_page(after, 2), ([], after))
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "feeds.json"
            rss = RssFetcherService(path, seed_default_data=False)
            for n in range(2):
                fid = rss.add_feed(f"https://example.org/{n}").feed_id
                rows = [RssItem(fid, 99 - i, i, 1, "Title", "", "") for i in range(10)]
                with patch("rss_fetcher.parse_feed_xml", return_value=("feed", rows)):
                    rss.ingest_feed_xml(fid, b"")
            page, pos = rss.pull_page(0, 16)
            self.assertEqual(len(page), 16)
            rss.remove_feed(1)
            remaining, end = RssFetcherService(path).pull_page(pos, 16)
            self.assertEqual([i.article_id for i in remaining], [93, 92, 91, 90])
            self.assertEqual(end, 20)
        proxy = AiProxyService()
        token = "€" * 400
        with patch.object(proxy._provider, "stream_tokens", return_value=iter([token])):
            chunks = proxy.stream_completion("page", 1, "Hi")
        self.assertTrue(chunks[-1].is_final)
        self.assertTrue(all(len(c.token_text.encode()) <= 511 for c in chunks))
        self.assertEqual("".join(c.token_text for c in chunks), token)

    def test_bot_cursor_recovery_and_replies(self) -> None:
        from unittest.mock import patch

        updates = [
            {"update_id": 170, "message": {"message_id": 90, "text": "€" * 100,
                "chat": {"id": -1, "type": "supergroup", "title": "Group"}}},
            {"update_id": 175, "channel_post": {"message_id": 2, "caption": "News",
                "chat": {"id": -2, "type": "channel", "title": "Channel"}}},
        ]
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "telegram.json"
            gateway = BotApiTelegramGateway("synthetic", state_path=path)
            with patch.object(gateway, "_api_call", return_value=updates):
                page, cursor = gateway.pull_updates(0, 1)
            self.assertEqual((cursor, page[0].sender, page[0].flags), (170, "Group", 8))
            self.assertEqual(page[0].preview, "€" * 85)
            restored = BotApiTelegramGateway("synthetic", state_path=path)
            with patch.object(restored, "_api_call", return_value=[]):
                legacy, update_id = restored.pull_updates(cursor, 1)
                positional, position = restored.pull_page(1, 1)
            self.assertEqual((update_id, position), (175, 2))
            self.assertEqual(legacy, positional)
            self.assertEqual((legacy[0].message_id, legacy[0].flags), (2, 4))
            with patch.object(restored, "_api_call", return_value={"message_id": 8}) as send:
                receipt = restored.send_message(-2, "reply", "42.7", 2)
                self.assertEqual(restored.send_message(-2, "reply", "42.7", 2), receipt)
                send.assert_called_once_with("sendMessage", {
                    "chat_id": -2, "text": "reply", "reply_parameters": {"message_id": 2}
                })

    def test_failed_pulls_do_not_skip_data(self) -> None:
        from unittest.mock import MagicMock

        relay = MagicMock()
        conn = relay._open_imap.return_value.__enter__.return_value
        conn.select.return_value = ("OK", [])
        conn.uid.side_effect = [("OK", [b"14 11 12 9"]), ("NO", [])]
        with self.assertRaisesRegex(RuntimeError, "UID 11"):
            ImapSmtpMailRelay.pull_digests(relay, since_uid=10, limit=1)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "rss.json"
            path.write_text('{"positions":[1],"next_position":2}', encoding="utf-8")
            with self.assertRaises(RssFetcherError):
                RssFetcherService(path)

    def test_mail_html_rfc822_and_persistence(self) -> None:
        self.assertEqual(
            html_to_plain_text("<html><head><style>p{color:red}</style></head><body><p>Hello</p><script>bad()</script><div>World</div></body></html>"),
            "Hello World",
        )
        raw_email = (
            b"From: =?utf-8?B?0JDQu9C40YHQsA==?= <alice@example.org>\r\n"
            b"Subject: Field Report\r\n"
            b"Date: Tue, 24 Dec 2024 12:00:00 +0000\r\n"
            b"MIME-Version: 1.0\r\n"
            b"Content-Type: multipart/mixed; boundary=\"B1\"\r\n\r\n"
            b"--B1\r\nContent-Type: text/html; charset=utf-8\r\n\r\n"
            b"<p>Battery <b>92%</b> &amp; GPS lock.</p>\r\n"
            b"--B1\r\nContent-Type: application/octet-stream\r\n"
            b"Content-Disposition: attachment; filename=\"log.bin\"\r\n\r\n"
            b"DATA\r\n--B1--\r\n"
        )
        digest = parse_rfc822_to_digest(1, 50, raw_email)
        self.assertIn("Алиса", digest.sender)
        self.assertEqual(digest.subject, "Field Report")
        self.assertEqual(digest.snippet, "Battery 92% & GPS lock.")
        self.assertTrue(bool(digest.flags & FLAG_HAS_ATTACHMENT))

        with tempfile.TemporaryDirectory() as tmp:
            state = Path(tmp) / "mail_state.json"
            relay1 = LoopbackMailRelay(state_path=state)
            r1 = relay1.send_mail(1, "ops@example.org", "Test", "Body", client_msg_id="m-1")
            r2 = relay1.send_mail(1, "ops@example.org", "Test", "Body", client_msg_id="m-1")
            self.assertEqual(r1, r2)
            relay1.ingest_raw_rfc822(1, raw_email)

            relay2 = LoopbackMailRelay(state_path=state)
            self.assertEqual(relay2.send_mail(1, "ops@example.org", "Test", "Body", client_msg_id="m-1"), r1)
            pulled = relay2.pull_digests(1, since_uid=99)
            self.assertTrue(any(d.subject == "Field Report" for d in pulled))

    def test_rss_atom_opml_and_ssrf_guard(self) -> None:
        rss_xml = (
            b'<?xml version="1.0" encoding="UTF-8"?>'
            b"<rss version=\"2.0\"><channel><title>Radio Weekly</title>"
            b"<item><title>LoRa Range</title><link>https://example.org/lora</link>"
            b"<guid>g1</guid><description>&lt;p&gt;15 km line of sight.&lt;/p&gt;</description>"
            b"<pubDate>Tue, 24 Dec 2024 10:00:00 GMT</pubDate></item></channel></rss>"
        )
        title, items = parse_feed_xml(7, rss_xml)
        self.assertEqual(title, "Radio Weekly")
        self.assertEqual(len(items), 1)
        self.assertEqual(items[0].summary, "15 km line of sight.")

        atom_xml = (
            '<?xml version="1.0" encoding="UTF-8"?>'
            '<feed xmlns="http://www.w3.org/2005/Atom"><title>Atom Feed</title>'
            "<entry><id>e1</id><title>Привет</title>"
            '<link rel="alternate" href="https://example.org/ru"/>'
            "<updated>2024-12-24T11:00:00Z</updated>"
            "<summary>Тест Atom 1.0</summary></entry></feed>"
        ).encode("utf-8")
        atitle, aitems = parse_feed_xml(8, atom_xml)
        self.assertEqual(atitle, "Atom Feed")
        self.assertEqual(aitems[0].title, "Привет")
        self.assertEqual(aitems[0].url, "https://example.org/ru")

        with self.assertRaises(RssFetcherError):
            validate_feed_url("file:///etc/passwd")
        with self.assertRaises(RssFetcherError):
            validate_feed_url("http://127.0.0.1/feed.xml", allow_private_hosts=False)
        with self.assertRaises(RssFetcherError):
            validate_feed_url("http://100.64.0.1/feed.xml", allow_private_hosts=False)
        with self.assertRaises(RssFetcherError):
            validate_feed_url("http://[::ffff:127.0.0.1]/feed.xml", allow_private_hosts=False)
        with self.assertRaises(RssFetcherError):
            validate_feed_url("http://169.254.169.254/latest/meta-data/", allow_private_hosts=False)

        # Redirect handler must reject SSRF redirect targets and excessive hops
        handler = _SafeRedirectHandler(allow_private_hosts=False, max_hops=2)
        dummy_req = urllib.request.Request("https://example.org/feed.xml")
        with self.assertRaises(RssFetcherError):
            handler.redirect_request(dummy_req, None, 302, "Found", {}, "http://127.0.0.1:8444/healthz")
        handler_hops = _SafeRedirectHandler(allow_private_hosts=True, max_hops=1)
        handler_hops.redirect_request(dummy_req, None, 302, "Found", {}, "http://127.0.0.1/a")
        with self.assertRaises(RssFetcherError):
            handler_hops.redirect_request(dummy_req, None, 302, "Found", {}, "http://127.0.0.1/b")

        # IMAP folder injection guards
        self.assertEqual(validate_imap_folder("INBOX"), "INBOX")
        for bad_folder in ("", "INBOX\r\nLOGOUT", "INBOX\x00", 'INBOX"', "A" * 129):
            with self.assertRaises(ValueError):
                validate_imap_folder(bad_folder)
        imap_relay = ImapSmtpMailRelay("imap.example.org", 993, "smtp.example.org", 465, "u", "p")
        with self.assertRaises(ValueError):
            imap_relay.pull_digests(1, folder="INBOX\r\nEXAMINE secret")

        # Telegram Bot API media size cap (must raise before buffering unbounded bytes)
        gw = BotApiTelegramGateway("dummy-token", base_url="http://127.0.0.1:1")
        gw._media_file_ids[(1, 1)] = "fid-oversize"

        class _OversizeResp:
            def __enter__(self) -> "_OversizeResp":
                return self

            def __exit__(self, *args: object) -> None:
                return None

            def read(self, n: int = -1) -> bytes:
                assert n == MAX_MEDIA_BYTES + 1
                return b"\x00" * (MAX_MEDIA_BYTES + 1)

        gw._api_call = lambda method, params=None: {"file_path": "photos/big.jpg"}  # type: ignore[method-assign]
        orig_urlopen = urllib.request.urlopen
        try:
            urllib.request.urlopen = lambda url, timeout=10.0: _OversizeResp()  # type: ignore[assignment]
            with self.assertRaises(RuntimeError):
                gw.fetch_media_preview(1, 1)
        finally:
            urllib.request.urlopen = orig_urlopen  # type: ignore[assignment]

        with tempfile.TemporaryDirectory() as tmp:
            svc = RssFetcherService(Path(tmp) / "rss_state.json", seed_default_data=False)
            opml = (
                '<?xml version="1.0"?><opml version="2.0"><body>'
                '<outline text="Tech"><outline title="Kernel" xmlUrl="https://example.org/k.xml"/></outline>'
                "</body></opml>"
            )
            self.assertEqual(svc.import_opml(opml), 1)
            exported = svc.export_opml()
            self.assertIn("https://example.org/k.xml", exported)
            fid = svc.list_feeds()[0].feed_id
            self.assertEqual(svc.ingest_feed_xml(fid, rss_xml), 1)
            svc2 = RssFetcherService(Path(tmp) / "rss_state.json", seed_default_data=False)
            self.assertEqual(len(svc2.pull_items(fid)), 1)

    def test_tls13_aes_128_gcm_sha256_interop(self) -> None:
        asyncio.run(self._run_tls13_aes_128_gcm_sha256_interop())

    async def _run_tls13_aes_128_gcm_sha256_interop(self) -> None:
        """Regression test forcing OpenSSL TLS 1.3 TLS_AES_128_GCM_SHA256 (0x1301)."""
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            cert_path = tmp_path / "server.crt"
            key_path = tmp_path / "server.key"
            _generate_self_signed_cert(cert_path, key_path)

            cfg = BridgeServerConfig(
                host="127.0.0.1",
                port=0,
                cert_path=str(cert_path),
                key_path=str(key_path),
                auth_token="secret-gbx-128",
                data_dir=str(tmp_path / "data"),
            )
            server = CompanionBridgeServer(cfg)
            negotiated: list[tuple[str, str, int] | None] = []
            orig_accept = server._accept_client

            async def _recording_accept(
                reader: asyncio.StreamReader, writer: asyncio.StreamWriter
            ) -> None:
                ssl_obj = writer.get_extra_info("ssl_object")
                negotiated.append(ssl_obj.cipher() if ssl_obj is not None else None)
                await orig_accept(reader, writer)

            server._accept_client = _recording_accept  # type: ignore[method-assign]
            await server.start()
            proc: asyncio.subprocess.Process | None = None
            try:
                proc = await asyncio.create_subprocess_exec(
                    "openssl",
                    "s_client",
                    "-connect",
                    f"127.0.0.1:{server.bound_port}",
                    "-tls1_3",
                    "-ciphersuites",
                    "TLS_AES_128_GCM_SHA256",
                    "-CAfile",
                    str(cert_path),
                    "-verify_return_error",
                    "-quiet",
                    "-no_ign_eof",
                    stdin=asyncio.subprocess.PIPE,
                    stdout=asyncio.subprocess.PIPE,
                    stderr=asyncio.subprocess.PIPE,
                )
                assert proc.stdin is not None and proc.stdout is not None

                proc.stdin.write(encode_frame(MessageType.HELLO, 1, b"secret-gbx-128"))
                await proc.stdin.drain()
                hello_ack = await asyncio.wait_for(read_frame(proc.stdout), timeout=5.0)
                self.assertEqual(hello_ack.msg_type, MessageType.HELLO_ACK)
                self.assertEqual(hello_ack.payload, BRIDGE_HELLO_BANNER)

                proc.stdin.write(encode_frame(MessageType.PING, 2, b"tls13-0x1301"))
                await proc.stdin.drain()
                pong = await asyncio.wait_for(read_frame(proc.stdout), timeout=5.0)
                self.assertEqual(pong.msg_type, MessageType.PONG)
                self.assertEqual(pong.payload, b"tls13-0x1301")

                proc.stdin.write(
                    encode_frame(MessageType.OUTBOX_PUSH, 3, cbor_dumps({"op": "bridge_health"}))
                )
                await proc.stdin.drain()
                health_frame = await asyncio.wait_for(read_frame(proc.stdout), timeout=5.0)
                self.assertEqual(health_frame.msg_type, MessageType.OUTBOX_ACK)
                health = cbor_loads(health_frame.payload)
                self.assertTrue(health["ok"])
                self.assertEqual(health["status"], "healthy")
                self.assertEqual(health["tls_version"], "TLSv1.3")

                proc.stdin.close()
                stderr_bytes = b""
                if proc.stderr is not None:
                    stderr_bytes = await asyncio.wait_for(proc.stderr.read(), timeout=5.0)
                rc = await asyncio.wait_for(proc.wait(), timeout=5.0)
                self.assertEqual(rc, 0, msg=stderr_bytes.decode("utf-8", errors="replace"))
                self.assertEqual(negotiated, [("TLS_AES_128_GCM_SHA256", "TLSv1.3", 128)])
            finally:
                if proc is not None and proc.returncode is None:
                    proc.kill()
                    await proc.wait()
                await server.stop()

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
            ai_proxy = AiProxyService(provider=MockAiProvider(), max_tokens_per_session=12)
            cfg = BridgeServerConfig(
                host="127.0.0.1",
                port=0,
                cert_path=str(cert_path),
                key_path=str(key_path),
                auth_token="secret-gbx-token",
                data_dir=str(tmp_path / "backups"),
                max_ai_tokens=12,
                health_host="127.0.0.1",
                health_port=0,
            )
            server = CompanionBridgeServer(cfg, ai_proxy=ai_proxy, backup_store=store, telegram=LoopbackTelegramGateway(), mail_relay=LoopbackMailRelay(), rss_fetcher=RssFetcherService(seed_default_data=True))
            await server.start()
            w = None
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

                # Mail digest pull & idempotent send over TLS 1.3
                await write_frame(w, MessageType.MAIL_DIGEST, 15, cbor_dumps({"account_id": 1, "since_uid": 0}))
                mail_digests = []
                while True:
                    f = await read_frame(r)
                    if f.msg_type == MessageType.OUTBOX_ACK:
                        self.assertTrue(cbor_loads(f.payload)["ok"])
                        break
                    self.assertEqual(f.msg_type, MessageType.MAIL_DIGEST)
                    mail_digests.append(decode_mail_digest(f.payload))
                self.assertGreaterEqual(len(mail_digests), 2)

                await write_frame(
                    w,
                    MessageType.OUTBOX_PUSH,
                    16,
                    cbor_dumps({"op": "mail_send", "account_id": 1, "to": "ops@gearbox6.local", "subject": "Ping", "body": "OK", "client_msg_id": "mail-1"}),
                )
                mail_ack = cbor_loads((await read_frame(r)).payload)
                self.assertTrue(mail_ack["ok"] and mail_ack["receipt"]["client_msg_id"] == "mail-1")

                # RSS item pull & feed management over TLS 1.3
                await write_frame(w, MessageType.RSS_ITEM, 17, cbor_dumps({"limit": 8}))
                rss_items = []
                while True:
                    f = await read_frame(r)
                    if f.msg_type == MessageType.OUTBOX_ACK:
                        self.assertTrue(cbor_loads(f.payload)["ok"])
                        break
                    self.assertEqual(f.msg_type, MessageType.RSS_ITEM)
                    rss_items.append(decode_rss_item(f.payload))
                self.assertGreaterEqual(len(rss_items), 2)

                await write_frame(w, MessageType.OUTBOX_PUSH, 18, cbor_dumps({"op": "rss_export_opml"}))
                opml_ack = cbor_loads((await read_frame(r)).payload)
                self.assertTrue(opml_ack["ok"] and "<opml" in opml_ack["opml_xml"])

                # Bridge health over CBOR & live HTTP /healthz endpoint
                await write_frame(w, MessageType.OUTBOX_PUSH, 19, cbor_dumps({"op": "bridge_health"}))
                health_cbor = cbor_loads((await read_frame(r)).payload)
                self.assertTrue(health_cbor["ok"] and health_cbor["status"] == "healthy")
                self.assertTrue(bool(health_cbor["spki_sha256_pin"]))

                first = await server._complete_once("test-a", 33, "test", "", "33.unique")
                replay = await server._complete_once("test-b", 33, "test", "", "33.unique")
                self.assertIs(first, replay)
                with self.assertRaises(AiProxyError):
                    await server._complete_once("test-b", 33, "changed", "", "33.unique")

                # Invalid controls must produce one error and leave the stream usable.
                for seq, (kind, payload) in enumerate((
                    (MessageType.TELEGRAM_DIGEST, cbor_dumps({"after": []})),
                    (MessageType.MAIL_DIGEST, cbor_dumps({"limit": False})),
                    (MessageType.RSS_ITEM, cbor_dumps({"feed_id": {}})),
                    (MessageType.RSS_ITEM, cbor_dumps({"limit": 0})),
                    (MessageType.OUTBOX_PUSH, cbor_dumps({"op": "ai_complete", "prompt": 4})),
                ), 20):
                    await write_frame(w, kind, seq, payload)
                    reply = await read_frame(r)
                    self.assertEqual(reply.msg_type, MessageType.OUTBOX_ACK)
                    self.assertFalse(cbor_loads(reply.payload)["ok"])
                await write_frame(w, MessageType.OUTBOX_PUSH, 25, b'{"op":')
                self.assertFalse(json.loads((await read_frame(r)).payload)["ok"])
                await write_frame(w, MessageType.PING, 26, b"ready")
                self.assertEqual((await read_frame(r)).payload, b"ready")

                self.assertIsNotNone(server.bound_health_port)
                http_raw = await asyncio.to_thread(
                    lambda: urllib.request.urlopen(f"http://127.0.0.1:{server.bound_health_port}/healthz", timeout=3).read()
                )
                http_health = json.loads(http_raw.decode("utf-8"))
                self.assertTrue(http_health["ok"] and http_health["tls_port"] == server.bound_port)

                # Telegram QR login flow over TLS 1.3 (JSON control frames)
                await write_frame(w, MessageType.OUTBOX_PUSH, 27, b'{"op":"tg_auth_status"}')
                st0 = json.loads((await read_frame(r)).payload.decode("utf-8"))
                self.assertTrue(st0["ok"] and st0["state"] == "unauthenticated")

                await write_frame(w, MessageType.OUTBOX_PUSH, 28, b'{"op":"tg_qr_start"}')
                st1 = json.loads((await read_frame(r)).payload.decode("utf-8"))
                self.assertTrue(st1["ok"] and st1["state"] == "qr_pending" and st1["qr_url"].startswith("tg://login?token="))

                await write_frame(w, MessageType.OUTBOX_PUSH, 29, b'{"op":"tg_qr_poll"}')
                st2 = json.loads((await read_frame(r)).payload.decode("utf-8"))
                self.assertTrue(st2["ok"] and st2["state"] == "qr_pending")

                # Simulate phone scan triggering 2FA requirement
                server.telegram.approve_qr_login_for_test(require_2fa=True, password="secret", account="Tikhon")  # type: ignore[attr-defined]
                await write_frame(w, MessageType.OUTBOX_PUSH, 30, b'{"op":"tg_qr_poll"}')
                st3 = json.loads((await read_frame(r)).payload.decode("utf-8"))
                self.assertTrue(st3["ok"] and st3["state"] == "2fa_required")

                await write_frame(w, MessageType.OUTBOX_PUSH, 31, b'{"op":"tg_qr_2fa","password":"bad"}')
                st4 = json.loads((await read_frame(r)).payload.decode("utf-8"))
                self.assertTrue(st4["ok"] and st4["state"] == "2fa_required" and st4["error"] == "wrong_password")

                await write_frame(w, MessageType.OUTBOX_PUSH, 32, b'{"op":"tg_qr_2fa","password":"secret"}')
                st5 = json.loads((await read_frame(r)).payload.decode("utf-8"))
                self.assertTrue(st5["ok"] and st5["state"] == "authorized")

                await write_frame(w, MessageType.OUTBOX_PUSH, 33, b'{"op":"tg_logout"}')
                st6 = json.loads((await read_frame(r)).payload.decode("utf-8"))
                self.assertTrue(st6["ok"] and st6["state"] == "unauthenticated")

            finally:
                if w is not None:
                    w.close()
                    await w.wait_closed()
                await server.stop()


if __name__ == "__main__":
    unittest.main(verbosity=2)
