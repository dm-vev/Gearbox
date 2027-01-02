#!/usr/bin/env python3
"""Live TLS 1.3 CompanionBridge server (gearbox-bridge) for Gearbox6 OS.

Wire-compatible with Api/Companion/{BridgeFrame,BridgeMessage,CborMini}Codec.
Dispatches Telegram, Mail (IMAP/SMTP), RSS/Atom, Media transcoding, AI proxy,
and encrypted Backup over asyncio TLS 1.3, plus an optional HTTP /healthz server.
"""

from __future__ import annotations

import argparse
import asyncio
import base64
from dataclasses import asdict, dataclass
import hashlib
import json
import os
from pathlib import Path
import secrets
import signal
import ssl
import subprocess
import sys
import time
from typing import Any

_BRIDGE_DIR = str(Path(__file__).resolve().parent)
if _BRIDGE_DIR not in sys.path:
    sys.path.insert(0, _BRIDGE_DIR)

from ai_proxy import AiProxyError, AiProxyService, DEFAULT_SESSION_TOKEN_BUDGET, TokenBudgetExceededError
from backup_store import BackupIntegrityError, BackupStore, BackupStoreError
import bridge_framing as bf
from bridge_selftest import BridgeHandler, build_golden_vectors, run_selftest
from cbor_codec import CborError, dumps as cbor_dumps, loads as cbor_loads
from mail_relay import MailRelay, create_mail_relay
from media_transcoder import TranscodeError, transcode_to_rgb565
from rss_fetcher import RssFetcherError, RssFetcherService
from telegram_gateway import BotApiTelegramGateway, TelegramGateway, create_telegram_gateway

BRIDGE_VERSION = "1.2.0"
CAPABILITY_MASK = (1 << 0) | (1 << 1) | (1 << 2) | (1 << 3) | (1 << 4) | (1 << 5)


def _json_bytes(obj: dict[str, Any]) -> bytes:
    return json.dumps(obj, separators=(",", ":"), ensure_ascii=False).encode("utf-8")


def _is_cbor_map(payload: bytes) -> bool:
    return bool(payload) and ((0xA0 <= payload[0] <= 0xBB) or payload[0] == 0xBF)


def _decode_control_payload(payload: bytes) -> tuple[dict[str, Any], bool]:
    """Decode control payload from CBOR map or JSON object -> (dict, used_cbor)."""
    if not payload:
        return {}, False
    is_cbor = _is_cbor_map(payload)
    try:
        data = cbor_loads(payload) if is_cbor else json.loads(payload.decode("utf-8"))
    except (RecursionError, TypeError, OverflowError) as exc:
        raise ValueError("invalid control data") from exc
    if not isinstance(data, dict):
        raise (CborError if is_cbor else ValueError)("control payload must be a map/object")
    for key in ("limit", "after", "since_message_id", "account_id", "since_uid",
                "feed_id", "since_article_id", "request_id", "reply_to"):
        if key not in data:
            continue
        value = data[key]
        if type(value) is not int or not 0 <= value < 1 << 64:
            raise ValueError(f"invalid {key}")
    if "limit" in data and not 1 <= data["limit"] <= 256:
        raise ValueError("invalid page limit")
    if "refresh" in data and not isinstance(data["refresh"], bool):
        raise ValueError("invalid refresh flag")
    for key in ("op", "client_request_id", "client_msg_id", "text", "to", "body", "subject", "model", "prompt", "folder"):
        if key in data:
            if not isinstance(data[key], str):
                raise ValueError(f"invalid {key}")
            data[key].encode("utf-8")
    return data, is_cbor


def _extract_hello_token(payload: bytes) -> str:
    if _is_cbor_map(payload) or payload.startswith(b"{"):
        try:
            data, _ = _decode_control_payload(payload)
            if isinstance(data.get("token"), str):
                return data["token"]
        except (UnicodeDecodeError, json.JSONDecodeError, CborError, ValueError):
            pass
    return payload.decode("utf-8", errors="replace")


def compute_cert_spki_sha256(cert_path: str) -> str:
    """Compute SPKI SHA-256 pin (base64 + hex) for a PEM certificate using openssl."""
    if not cert_path or not Path(cert_path).is_file():
        return ""
    try:
        pub = subprocess.run(
            ["openssl", "x509", "-in", cert_path, "-pubkey", "-noout"],
            check=True,
            capture_output=True,
        )
        der = subprocess.run(
            ["openssl", "pkey", "-pubin", "-outform", "der"],
            input=pub.stdout,
            check=True,
            capture_output=True,
        )
        digest = hashlib.sha256(der.stdout).digest()
        return base64.b64encode(digest).decode("ascii")
    except (OSError, subprocess.SubprocessError):
        return ""


@dataclass
class BridgeServerConfig:
    host: str = "127.0.0.1"
    port: int = 8443
    cert_path: str = ""
    key_path: str = ""
    ca_cert_path: str | None = None
    auth_token: str | None = None
    allow_unauthenticated: bool = False
    data_dir: str = "./bridge_data"
    max_ai_tokens: int = DEFAULT_SESSION_TOKEN_BUDGET
    health_host: str = "127.0.0.1"
    health_port: int | None = None


def build_ssl_context(cert_path: str, key_path: str, ca_cert_path: str | None = None) -> ssl.SSLContext:
    """Build a strict TLS 1.3 server SSLContext (optionally enforcing mTLS)."""
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_3
    ctx.load_cert_chain(certfile=cert_path, keyfile=key_path)
    if ca_cert_path:
        ctx.load_verify_locations(cafile=ca_cert_path)
        ctx.verify_mode = ssl.CERT_REQUIRED
    return ctx


class CompanionBridgeServer:
    """Asyncio TLS 1.3 companion bridge server with auth, replay guard, and services."""

    def __init__(
        self,
        config: BridgeServerConfig,
        *,
        telegram: TelegramGateway | None = None,
        mail_relay: MailRelay | None = None,
        rss_fetcher: RssFetcherService | None = None,
        ai_proxy: AiProxyService | None = None,
        backup_store: BackupStore | None = None,
    ) -> None:
        self.config = config
        data_root = Path(config.data_dir)
        data_root.mkdir(parents=True, exist_ok=True)
        self.telegram = telegram if telegram is not None else create_telegram_gateway(data_root)
        self.mail_relay = mail_relay if mail_relay is not None else create_mail_relay(data_root)
        self.rss_fetcher = (
            rss_fetcher
            if rss_fetcher is not None
            else RssFetcherService(data_root / "rss_live.json", seed_default_data=False)
        )
        self.ai_proxy = (
            ai_proxy
            if ai_proxy is not None
            else AiProxyService(max_tokens_per_session=config.max_ai_tokens)
        )
        self.backup_store = backup_store if backup_store is not None else BackupStore(data_root)
        self._server: asyncio.AbstractServer | None = None
        self._health_server: asyncio.AbstractServer | None = None
        self._tasks: set[asyncio.Task[None]] = set()
        self._bound_port: int = config.port
        self._bound_health_port: int | None = None
        self._started_monotonic: float = time.monotonic()
        self._total_sessions: int = 0
        self._send_lock = asyncio.Lock()
        self._ai_lock = asyncio.Lock()
        self._ai_replies: dict[str, tuple[bytes, list[bf.AiChunk]]] = {}
        self._spki_sha256: str = compute_cert_spki_sha256(config.cert_path)

    @property
    def bound_port(self) -> int:
        return self._bound_port

    @property
    def bound_health_port(self) -> int | None:
        return self._bound_health_port

    def health_snapshot(self) -> dict[str, Any]:
        return {
            "ok": True,
            "status": "healthy" if self._server is not None else "starting",
            "version": BRIDGE_VERSION,
            "tls_version": "TLSv1.3",
            "tls_port": self._bound_port,
            "mtls_required": bool(self.config.ca_cert_path),
            "auth_required": not self.config.allow_unauthenticated,
            "spki_sha256_pin": self._spki_sha256,
            "capabilities_mask": CAPABILITY_MASK,
            "uptime_sec": int(time.monotonic() - self._started_monotonic),
            "active_sessions": len(self._tasks),
            "total_sessions": self._total_sessions,
            "services": {
                "telegram": self.telegram.status(),
                "mail": self.mail_relay.status(),
                "rss": self.rss_fetcher.status(),
                "ai": self.ai_proxy.status(),
                "backup": self.backup_store.stats(),
            },
        }

    async def start(self) -> None:
        self._started_monotonic = time.monotonic()
        ssl_ctx = build_ssl_context(self.config.cert_path, self.config.key_path, self.config.ca_cert_path)
        self._server = await asyncio.start_server(
            self._accept_client, host=self.config.host, port=self.config.port, ssl=ssl_ctx
        )
        if self._server.sockets:
            self._bound_port = int(self._server.sockets[0].getsockname()[1])
        if self.config.health_port is not None:
            self._health_server = await asyncio.start_server(
                self._accept_health_http, host=self.config.health_host, port=self.config.health_port
            )
            if self._health_server.sockets:
                self._bound_health_port = int(self._health_server.sockets[0].getsockname()[1])

    async def stop(self) -> None:
        if self._health_server is not None:
            self._health_server.close()
            await self._health_server.wait_closed()
            self._health_server = None
        if self._server is not None:
            self._server.close()
            await self._server.wait_closed()
            self._server = None
        for task in list(self._tasks):
            task.cancel()
        if self._tasks:
            await asyncio.gather(*self._tasks, return_exceptions=True)
            self._tasks.clear()

    async def _accept_health_http(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        try:
            raw_line = await asyncio.wait_for(reader.readline(), timeout=3.0)
            parts = raw_line.decode("ascii", errors="replace").strip().split()
            method = parts[0] if len(parts) >= 1 else ""
            path = parts[1].split("?", 1)[0] if len(parts) >= 2 else ""
            # Drain remaining request headers (bounded)
            for _ in range(32):
                hdr = await asyncio.wait_for(reader.readline(), timeout=1.0)
                if hdr in (b"", b"\r\n", b"\n"):
                    break
            if method == "GET" and path in ("/health", "/healthz", "/readyz"):
                body = _json_bytes(self.health_snapshot())
                status_line = b"HTTP/1.1 200 OK\r\n"
            else:
                body = _json_bytes({"ok": False, "error": "not_found"})
                status_line = b"HTTP/1.1 404 Not Found\r\n"
            resp = (
                status_line
                + b"Content-Type: application/json\r\n"
                + f"Content-Length: {len(body)}\r\n".encode("ascii")
                + b"Connection: close\r\n\r\n"
                + body
            )
            writer.write(resp)
            await writer.drain()
        except (asyncio.TimeoutError, OSError):
            pass
        finally:
            writer.close()
            try:
                await writer.wait_closed()
            except OSError:
                pass

    async def _send_ack(
        self, writer: asyncio.StreamWriter, seq_id: int, body: dict[str, Any], *, use_cbor: bool = False
    ) -> None:
        await bf.write_frame(
            writer, bf.MessageType.OUTBOX_ACK, seq_id, cbor_dumps(body) if use_cbor else _json_bytes(body)
        )

    async def _accept_client(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        task = asyncio.current_task()
        if task is not None:
            self._tasks.add(task)
        self._total_sessions += 1
        try:
            await self._session_loop(reader, writer)
        finally:
            writer.close()
            try:
                await writer.wait_closed()
            except OSError:
                pass
            if task is not None:
                self._tasks.discard(task)

    async def _session_loop(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        session_id, replay, authenticated = secrets.token_hex(8), bf.ReplayWindowGuard(64, True), False
        while True:
            try:
                frame = await bf.read_frame(reader)
            except (asyncio.IncompleteReadError, ConnectionResetError, ssl.SSLError):
                return
            except bf.FrameCodecError as exc:
                await self._send_ack(writer, 0, {"ok": False, "error": str(exc)})
                return
            if frame.msg_type == bf.MessageType.HELLO:
                ok = self.config.allow_unauthenticated or bf.verify_auth_token(
                    self.config.auth_token, _extract_hello_token(frame.payload)
                )
                if not ok:
                    await self._send_ack(writer, frame.seq_id, {"ok": False, "error": "auth_failed"})
                    return
                if not await self._check_replay(writer, replay, frame.seq_id):
                    continue
                authenticated = True
                await bf.write_frame(writer, bf.MessageType.HELLO_ACK, frame.seq_id, bf.BRIDGE_HELLO_BANNER)
                continue
            if not authenticated:
                await self._send_ack(writer, frame.seq_id, {"ok": False, "error": "unauthenticated"})
                return
            if not await self._check_replay(writer, replay, frame.seq_id):
                continue
            await self._dispatch(writer, session_id, frame)

    async def _check_replay(self, writer: asyncio.StreamWriter, replay: bf.ReplayWindowGuard, seq_id: int) -> bool:
        try:
            replay.accept(seq_id)
            return True
        except bf.ReplayError as exc:
            await self._send_ack(writer, seq_id, {"ok": False, "error": "replay_rejected", "reason": str(exc)})
            return False

    async def _dispatch(self, writer: asyncio.StreamWriter, session_id: str, frame: bf.BridgeFrame) -> None:
        mt = frame.msg_type
        if mt == bf.MessageType.PING:
            await bf.write_frame(writer, bf.MessageType.PONG, frame.seq_id, frame.payload)
        elif mt == bf.MessageType.TELEGRAM_DIGEST:
            await self._handle_telegram_pull(writer, frame)
        elif mt == bf.MessageType.MAIL_DIGEST:
            await self._handle_mail_pull(writer, frame)
        elif mt == bf.MessageType.RSS_ITEM:
            await self._handle_rss_pull(writer, frame)
        elif mt == bf.MessageType.AI_CHUNK:
            try:
                req = bf.decode_ai_chunk(frame.payload)
                await self._handle_ai(writer, session_id, frame.seq_id, req.request_id, req.token_text)
            except bf.FrameCodecError as exc:
                await self._send_ack(writer, frame.seq_id, {"ok": False, "error": "bad_request", "detail": str(exc)})
        elif mt == bf.MessageType.BACKUP_CHUNK:
            await self._handle_backup_chunk(writer, frame)
        elif mt == bf.MessageType.OUTBOX_PUSH:
            await self._handle_outbox(writer, session_id, frame)
        else:
            await self._send_ack(writer, frame.seq_id, {"ok": False, "error": f"unsupported_type:{int(mt)}"})

    async def _send_once(self, send, *args):
        # Serialize receipt lookup, provider dispatch and receipt persistence across reconnects.
        async with self._send_lock:
            return await asyncio.to_thread(send, *args)

    async def _handle_telegram_pull(self, writer: asyncio.StreamWriter, frame: bf.BridgeFrame) -> None:
        use_cbor = _is_cbor_map(frame.payload)
        try:
            params, use_cbor = _decode_control_payload(frame.payload)
            limit = int(params.get("limit", 16))
            if "after" in params:
                digests, position = await asyncio.to_thread(self.telegram.pull_page, int(params["after"]), limit)
                continuation = {"next_cursor": position}
            else:
                cursor = int(params.get("since_message_id", 0))
                if isinstance(self.telegram, BotApiTelegramGateway):
                    digests, cursor = await asyncio.to_thread(self.telegram.pull_updates, cursor, limit)
                else:
                    digests = await asyncio.to_thread(self.telegram.pull_digests, cursor, limit)
                    cursor = max((d.message_id for d in digests), default=cursor)
                continuation = {"cursor": cursor}
        except (UnicodeDecodeError, json.JSONDecodeError, CborError, ValueError, RuntimeError, OSError) as exc:
            await self._send_ack(
                writer, frame.seq_id, {"ok": False, "error": "bad_request", "detail": str(exc)}, use_cbor=use_cbor
            )
            return
        for digest in digests:
            await bf.write_frame(writer, bf.MessageType.TELEGRAM_DIGEST, frame.seq_id, bf.encode_telegram_digest(digest))
        await self._send_ack(
            writer, frame.seq_id, {"ok": True, "op": "tg_pull_digests", "count": len(digests), **continuation}, use_cbor=use_cbor
        )

    async def _handle_mail_pull(self, writer: asyncio.StreamWriter, frame: bf.BridgeFrame) -> None:
        use_cbor = _is_cbor_map(frame.payload)
        try:
            params, use_cbor = _decode_control_payload(frame.payload)
            digests = await asyncio.to_thread(
                self.mail_relay.pull_digests,
                int(params.get("account_id", 1)),
                int(params.get("since_uid", 0)),
                int(params.get("limit", 16)),
                str(params.get("folder", "INBOX")),
            )
        except (UnicodeDecodeError, json.JSONDecodeError, CborError, ValueError, RuntimeError, OSError) as exc:
            await self._send_ack(
                writer, frame.seq_id, {"ok": False, "error": "mail_error", "detail": str(exc)}, use_cbor=use_cbor
            )
            return
        for digest in digests:
            await bf.write_frame(writer, bf.MessageType.MAIL_DIGEST, frame.seq_id, bf.encode_mail_digest(digest))
        await self._send_ack(
            writer, frame.seq_id, {"ok": True, "op": "mail_pull_digests", "count": len(digests)}, use_cbor=use_cbor
        )

    async def _handle_rss_pull(self, writer: asyncio.StreamWriter, frame: bf.BridgeFrame) -> None:
        use_cbor = _is_cbor_map(frame.payload)
        try:
            params, use_cbor = _decode_control_payload(frame.payload)
            fid = params.get("feed_id")
            feed_id = int(fid) if fid is not None else None
            if params.get("refresh"):
                if feed_id is not None:
                    await asyncio.to_thread(self.rss_fetcher.refresh_feed, feed_id)
                else:
                    summary = await asyncio.to_thread(self.rss_fetcher.refresh_all)
                    if summary["errors"]:
                        raise RssFetcherError("one or more feeds failed to refresh")
            limit = int(params.get("limit", 16))
            continuation = {}
            if "after" in params and feed_id is None:
                items, position = await asyncio.to_thread(self.rss_fetcher.pull_page, int(params["after"]), limit)
                continuation["next_cursor"] = position
            else:
                items = await asyncio.to_thread(
                    self.rss_fetcher.pull_items, feed_id, int(params.get("since_article_id", 0)), limit
                )
        except (UnicodeDecodeError, json.JSONDecodeError, CborError, ValueError, RssFetcherError, OSError) as exc:
            await self._send_ack(
                writer, frame.seq_id, {"ok": False, "error": "rss_error", "detail": str(exc)}, use_cbor=use_cbor
            )
            return
        for item in items:
            await bf.write_frame(writer, bf.MessageType.RSS_ITEM, frame.seq_id, bf.encode_rss_item(item))
        await self._send_ack(
            writer, frame.seq_id, {"ok": True, "op": "rss_pull_items", "count": len(items), **continuation}, use_cbor=use_cbor
        )

    async def _complete_once(
        self, session_id: str, request_id: int, prompt: str, model: str, client_id: str
    ) -> list[bf.AiChunk]:
        if not client_id:
            return await asyncio.to_thread(self.ai_proxy.stream_completion, session_id, request_id, prompt, model)
        if len(client_id) > 48:
            raise AiProxyError("invalid client request ID")
        signature = hashlib.sha256(json.dumps([request_id, model, prompt]).encode()).digest()
        # Replies survive device reconnects without writing conversation text to disk.
        async with self._ai_lock:
            cached = self._ai_replies.get(client_id)
            if cached is not None:
                if cached[0] != signature:
                    raise AiProxyError("request ID reused with changed parameters")
                return cached[1]
            chunks = await asyncio.to_thread(self.ai_proxy.stream_completion, session_id, request_id, prompt, model)
            if len(self._ai_replies) >= 8:
                del self._ai_replies[next(iter(self._ai_replies))]
            self._ai_replies[client_id] = (signature, chunks)
            return chunks

    async def _handle_ai(
        self, writer: asyncio.StreamWriter, session_id: str, seq_id: int, request_id: int, prompt: str,
        model: str = "", client_id: str = "",
    ) -> None:
        try:
            chunks = await self._complete_once(session_id, request_id, prompt, model, client_id)
        except TokenBudgetExceededError as exc:
            await self._send_ack(
                writer,
                seq_id,
                {"ok": False, "error": "token_budget_exceeded", "request_id": request_id, "detail": str(exc)},
            )
            return
        except AiProxyError as exc:
            await self._send_ack(writer, seq_id, {"ok": False, "error": "ai_error", "detail": str(exc)})
            return
        for chunk in chunks:
            await bf.write_frame(writer, bf.MessageType.AI_CHUNK, seq_id, bf.encode_ai_chunk(chunk))

    async def _handle_backup_chunk(self, writer: asyncio.StreamWriter, frame: bf.BridgeFrame) -> None:
        try:
            msg = bf.decode_backup_chunk(frame.payload)
            digest, stored_new, completed = await asyncio.to_thread(
                self.backup_store.ingest_wire_chunk,
                msg.snapshot_id,
                msg.chunk_index,
                msg.total_chunks,
                msg.plaintext_bytes,
                msg.ciphertext,
            )
            resp: dict[str, Any] = {
                "ok": True,
                "op": "backup_chunk",
                "snapshot_id": msg.snapshot_id,
                "chunk_index": msg.chunk_index,
                "sha256": digest,
                "stored_new": stored_new,
                "completed": completed,
            }
        except (bf.FrameCodecError, BackupIntegrityError, BackupStoreError) as exc:
            resp = {"ok": False, "error": "backup_rejected", "detail": str(exc)}
        await self._send_ack(writer, frame.seq_id, resp)

    async def _handle_outbox(self, writer: asyncio.StreamWriter, session_id: str, frame: bf.BridgeFrame) -> None:
        is_cbor = _is_cbor_map(frame.payload)
        if not is_cbor and not frame.payload.startswith(b"{"):
            await bf.write_frame(writer, bf.MessageType.OUTBOX_ACK, frame.seq_id, frame.payload[:8])
            return
        try:
            req, use_cbor = _decode_control_payload(frame.payload)
        except (UnicodeDecodeError, json.JSONDecodeError, CborError, ValueError) as exc:
            await self._send_ack(
                writer, frame.seq_id, {"ok": False, "error": "bad_request", "detail": str(exc)}, use_cbor=is_cbor
            )
            return
        op = req.get("op")
        try:
            if op == "bridge_health" or op == "bridge_capabilities":
                out: dict[str, Any] = self.health_snapshot()
            elif op == "tg_auth_status":
                st = await asyncio.to_thread(self.telegram.auth_status)
                out = {"ok": True, "op": "tg_auth_status", **asdict(st)}
            elif op == "tg_qr_start":
                st = await asyncio.to_thread(self.telegram.start_qr_login)
                out = {"ok": True, "op": "tg_qr_start", **asdict(st)}
            elif op == "tg_qr_poll":
                st = await asyncio.to_thread(self.telegram.poll_qr_login)
                out = {"ok": True, "op": "tg_qr_poll", **asdict(st)}
            elif op == "tg_qr_2fa":
                st = await asyncio.to_thread(self.telegram.submit_2fa_password, str(req.get("password", "")))
                out = {"ok": True, "op": "tg_qr_2fa", **asdict(st)}
            elif op == "tg_logout":
                st = await asyncio.to_thread(self.telegram.logout)
                out = {"ok": True, "op": "tg_logout", **asdict(st)}
            elif op == "tg_list_folders":
                folders = await asyncio.to_thread(self.telegram.list_folders)
                out = {"ok": True, "folders": [asdict(f) for f in folders]}
            elif op == "tg_list_dialogs":
                fid = req.get("folder_id")
                dialogs = await asyncio.to_thread(self.telegram.list_dialogs, int(fid) if fid is not None else None)
                out = {"ok": True, "dialogs": [asdict(d) for d in dialogs]}
            elif op == "tg_send":
                dialog = req["dialog_id"]
                if type(dialog) is not int or not -(1 << 63) <= dialog < 1 << 64 or not dialog:
                    raise ValueError("invalid dialog_id")
                if (1 << 63) <= dialog < (1 << 64):
                    dialog -= 1 << 64
                rcpt = await self._send_once(
                    self.telegram.send_message, dialog, str(req["text"]),
                    str(req.get("client_msg_id", "")), int(req.get("reply_to", 0))
                )
                out = {"ok": True, "op": "tg_send", "receipt": asdict(rcpt)}
            elif op == "tg_media_preview":
                blob = await asyncio.to_thread(
                    self.telegram.fetch_media_preview, int(req["dialog_id"]), int(req["message_id"])
                )
                img = await asyncio.to_thread(transcode_to_rgb565, blob.data, source_format=blob.source_format)
                out = {
                    "ok": True,
                    "op": "tg_media_preview",
                    "width": img.width,
                    "height": img.height,
                    "source_format": img.source_format,
                    "byte_len": len(img.rgb565_le),
                    "sha256": hashlib.sha256(img.rgb565_le).hexdigest(),
                }
            elif op == "mail_list_accounts":
                accts = await asyncio.to_thread(self.mail_relay.list_accounts)
                out = {"ok": True, "op": "mail_list_accounts", "accounts": [asdict(a) for a in accts]}
            elif op == "mail_list_folders":
                flds = await asyncio.to_thread(self.mail_relay.list_folders, int(req.get("account_id", 1)))
                out = {"ok": True, "op": "mail_list_folders", "folders": [asdict(f) for f in flds]}
            elif op == "mail_send":
                rcpt = await self._send_once(
                    self.mail_relay.send_mail,
                    int(req.get("account_id", 1)),
                    str(req["to"]),
                    str(req.get("subject", "")),
                    str(req.get("body", "")),
                    str(req.get("client_msg_id", "")),
                )
                out = {"ok": True, "op": "mail_send", "receipt": asdict(rcpt)}
            elif op == "rss_list_feeds":
                feeds = await asyncio.to_thread(self.rss_fetcher.list_feeds)
                out = {"ok": True, "op": "rss_list_feeds", "feeds": [asdict(f) for f in feeds]}
            elif op == "rss_add_feed":
                info = await asyncio.to_thread(
                    self.rss_fetcher.add_feed, str(req["url"]), str(req.get("title", "")), str(req.get("category", "General"))
                )
                out = {"ok": True, "op": "rss_add_feed", "feed": asdict(info)}
            elif op == "rss_remove_feed":
                removed = await asyncio.to_thread(self.rss_fetcher.remove_feed, int(req["feed_id"]))
                out = {"ok": True, "op": "rss_remove_feed", "removed": removed}
            elif op == "rss_refresh":
                fid = req.get("feed_id")
                if fid is not None:
                    added = await asyncio.to_thread(self.rss_fetcher.refresh_feed, int(fid))
                    out = {"ok": True, "op": "rss_refresh", "added": added}
                else:
                    summary = await asyncio.to_thread(self.rss_fetcher.refresh_all)
                    out = {"ok": True, "op": "rss_refresh", **summary}
            elif op == "rss_import_opml":
                added = await asyncio.to_thread(self.rss_fetcher.import_opml, str(req["opml_xml"]))
                out = {"ok": True, "op": "rss_import_opml", "added": added}
            elif op == "rss_export_opml":
                opml_xml = await asyncio.to_thread(self.rss_fetcher.export_opml)
                out = {"ok": True, "op": "rss_export_opml", "opml_xml": opml_xml}
            elif op == "ai_list_models":
                out = {"ok": True, "op": "ai_list_models", "models": self.ai_proxy.list_models()}
            elif op == "ai_complete":
                await self._handle_ai(
                    writer,
                    session_id,
                    frame.seq_id,
                    int(req.get("request_id", 1)),
                    str(req.get("prompt", "")),
                    str(req.get("model", "")),
                    req.get("client_request_id", ""),
                )
                return
            elif op == "backup_diff":
                missing = await asyncio.to_thread(self.backup_store.diff_missing_chunks, list(req.get("hashes", [])))
                out = {"ok": True, "op": "backup_diff", "missing": missing}
            elif op == "backup_list_snapshots":
                snaps = await asyncio.to_thread(self.backup_store.list_snapshots)
                out = {"ok": True, "op": "backup_list_snapshots", "snapshots": snaps}
            else:
                await bf.write_frame(writer, bf.MessageType.OUTBOX_ACK, frame.seq_id, frame.payload[:8])
                return
        except (KeyError, ValueError, TypeError, TranscodeError, RssFetcherError, RuntimeError, OSError) as exc:
            out = {"ok": False, "error": "bad_request", "detail": str(exc)}
        await self._send_ack(writer, frame.seq_id, out, use_cbor=use_cbor)


async def _run_probe_cli(args: argparse.Namespace) -> int:
    ca_file = args.ca_cert or args.cert or None
    ctx = ssl.create_default_context(ssl.Purpose.SERVER_AUTH, cafile=ca_file)
    ctx.minimum_version = ssl.TLSVersion.TLSv1_3
    if not ca_file:
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE
    probe_host = "127.0.0.1" if args.host in ("0.0.0.0", "::", "") else args.host
    reader, writer = await asyncio.open_connection(probe_host, args.port, ssl=ctx)
    try:
        ssl_obj = writer.get_extra_info("ssl_object")
        tls_ver = ssl_obj.version() if ssl_obj is not None else "unknown"
        await bf.write_frame(writer, bf.MessageType.HELLO, 1, (args.token or "").encode("utf-8"))
        hello_ack = await bf.read_frame(reader)
        if hello_ack.msg_type != bf.MessageType.HELLO_ACK or hello_ack.payload != bf.BRIDGE_HELLO_BANNER:
            print(json.dumps({"ok": False, "error": "hello_failed", "tls": tls_ver}), file=sys.stderr)
            return 1
        await bf.write_frame(writer, bf.MessageType.PING, 2, b"gbx-probe")
        pong = await bf.read_frame(reader)
        if pong.msg_type != bf.MessageType.PONG or pong.payload != b"gbx-probe":
            print(json.dumps({"ok": False, "error": "ping_failed", "tls": tls_ver}), file=sys.stderr)
            return 1
        await bf.write_frame(writer, bf.MessageType.OUTBOX_PUSH, 3, cbor_dumps({"op": "bridge_health"}))
        health_frame = await bf.read_frame(reader)
        health = cbor_loads(health_frame.payload)
        print(json.dumps({"ok": True, "probe_tls": tls_ver, "health": health}, indent=2))
        return 0
    finally:
        writer.close()
        try:
            await writer.wait_closed()
        except OSError:
            pass


async def _run_server_cli(args: argparse.Namespace) -> int:
    health_port = args.health_port if args.health_port and args.health_port > 0 else None
    cfg = BridgeServerConfig(
        host=args.host,
        port=args.port,
        cert_path=args.cert,
        key_path=args.key,
        ca_cert_path=args.ca_cert or None,
        auth_token=args.token or None,
        allow_unauthenticated=args.allow_unauthenticated,
        data_dir=args.data_dir,
        max_ai_tokens=args.max_ai_tokens,
        health_host=args.health_host,
        health_port=health_port,
    )
    server = CompanionBridgeServer(cfg)
    await server.start()
    stop_event = asyncio.Event()
    for sig in (signal.SIGINT, signal.SIGTERM):
        try:
            asyncio.get_running_loop().add_signal_handler(sig, stop_event.set)
        except NotImplementedError:
            pass
    health_msg = (
        f" | HTTP health on {cfg.health_host}:{server.bound_health_port}/healthz"
        if server.bound_health_port is not None
        else ""
    )
    print(f"gearbox-bridge v{BRIDGE_VERSION} TLS 1.3 listening on {cfg.host}:{server.bound_port}{health_msg}", flush=True)
    await stop_event.wait()
    await server.stop()
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Gearbox6 TLS 1.3 companion bridge server")
    for flag in ("--selftest", "--emit-golden", "--encode-frame", "--decode-frame", "--allow-unauthenticated", "--probe"):
        parser.add_argument(flag, action="store_true")
    parser.add_argument("--msg-type", type=int, default=int(bf.MessageType.PING))
    parser.add_argument("--seq-id", type=int, default=0)
    parser.add_argument("--payload-hex", default="")
    parser.add_argument("--frame-hex", default="")
    parser.add_argument("--cert", default=os.environ.get("GBX_CERT_PATH", ""))
    parser.add_argument("--key", default=os.environ.get("GBX_KEY_PATH", ""))
    parser.add_argument("--ca-cert", default=os.environ.get("GBX_CA_CERT_PATH", ""))
    parser.add_argument("--token", default=os.environ.get("GBX_AUTH_TOKEN", ""))
    parser.add_argument("--host", default=os.environ.get("GBX_HOST", "127.0.0.1"))
    parser.add_argument("--port", type=int, default=int(os.environ.get("GBX_PORT", "8443")))
    parser.add_argument("--health-host", default=os.environ.get("GBX_HEALTH_HOST", "127.0.0.1"))
    parser.add_argument("--health-port", type=int, default=int(os.environ.get("GBX_HEALTH_PORT", "0")))
    parser.add_argument("--data-dir", default=os.environ.get("GBX_DATA_DIR", "./bridge_data"))
    parser.add_argument(
        "--max-ai-tokens",
        type=int,
        default=int(os.environ.get("GBX_MAX_AI_TOKENS", str(DEFAULT_SESSION_TOKEN_BUDGET))),
    )
    args = parser.parse_args(argv)
    if args.selftest:
        return run_selftest()
    if args.emit_golden:
        print(json.dumps(build_golden_vectors(), indent=2))
        return 0
    if args.encode_frame:
        print(bf.encode_frame(bf.MessageType(args.msg_type), args.seq_id, bytes.fromhex(args.payload_hex)).hex())
        return 0
    if args.decode_frame:
        f = bf.decode_frame(bytes.fromhex(args.frame_hex))
        print(json.dumps({"msg_type": int(f.msg_type), "seq_id": f.seq_id, "payload_hex": f.payload.hex()}))
        return 0
    if args.probe:
        return asyncio.run(_run_probe_cli(args))
    if args.cert and args.key:
        return asyncio.run(_run_server_cli(args))
    parser.print_help()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
