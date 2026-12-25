#!/usr/bin/env python3
"""Live TLS 1.3 CompanionBridge server (gearbox-bridge) for Gearbox6 OS.

Wire-compatible with Api/Companion/{BridgeFrame,BridgeMessage,CborMini}Codec.
Dispatches Telegram, Media, AI proxy, and encrypted Backup over asyncio TLS 1.3.
"""

from __future__ import annotations

import argparse
import asyncio
from dataclasses import asdict, dataclass
import hashlib
import json
from pathlib import Path
import secrets
import signal
import ssl
import sys
from typing import Any

_BRIDGE_DIR = str(Path(__file__).resolve().parent)
if _BRIDGE_DIR not in sys.path:
    sys.path.insert(0, _BRIDGE_DIR)

from ai_proxy import AiProxyError, AiProxyService, DEFAULT_SESSION_TOKEN_BUDGET, TokenBudgetExceededError
from backup_store import BackupIntegrityError, BackupStore, BackupStoreError
import bridge_framing as bf
from bridge_selftest import BridgeHandler, build_golden_vectors, run_selftest
from cbor_codec import CborError, dumps as cbor_dumps, loads as cbor_loads
from media_transcoder import TranscodeError, transcode_to_rgb565
from telegram_gateway import TelegramGateway, create_telegram_gateway


def _json_bytes(obj: dict[str, Any]) -> bytes:
    return json.dumps(obj, separators=(",", ":"), ensure_ascii=False).encode("utf-8")


def _is_cbor_map(payload: bytes) -> bool:
    return bool(payload) and ((0xA0 <= payload[0] <= 0xBB) or payload[0] == 0xBF)


def _decode_control_payload(payload: bytes) -> tuple[dict[str, Any], bool]:
    """Decode control payload from CBOR map or JSON object -> (dict, used_cbor)."""
    if not payload:
        return {}, False
    is_cbor = _is_cbor_map(payload)
    data = cbor_loads(payload) if is_cbor else json.loads(payload.decode("utf-8"))
    if not isinstance(data, dict):
        raise (CborError if is_cbor else ValueError)("control payload must be a map/object")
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

    def __init__(self, config: BridgeServerConfig, *, telegram: TelegramGateway | None = None,
                 ai_proxy: AiProxyService | None = None, backup_store: BackupStore | None = None) -> None:
        self.config = config
        self.telegram = telegram if telegram is not None else create_telegram_gateway()
        self.ai_proxy = ai_proxy if ai_proxy is not None else AiProxyService(max_tokens_per_session=config.max_ai_tokens)
        self.backup_store = backup_store if backup_store is not None else BackupStore(config.data_dir)
        self._server: asyncio.AbstractServer | None = None
        self._tasks: set[asyncio.Task[None]] = set()
        self._bound_port: int = config.port

    @property
    def bound_port(self) -> int:
        return self._bound_port

    async def start(self) -> None:
        ssl_ctx = build_ssl_context(self.config.cert_path, self.config.key_path, self.config.ca_cert_path)
        self._server = await asyncio.start_server(self._accept_client, host=self.config.host, port=self.config.port, ssl=ssl_ctx)
        if self._server.sockets:
            self._bound_port = int(self._server.sockets[0].getsockname()[1])

    async def stop(self) -> None:
        if self._server is not None:
            self._server.close()
            await self._server.wait_closed()
            self._server = None
        for task in list(self._tasks):
            task.cancel()
        if self._tasks:
            await asyncio.gather(*self._tasks, return_exceptions=True)
            self._tasks.clear()

    async def _send_ack(self, writer: asyncio.StreamWriter, seq_id: int, body: dict[str, Any], *, use_cbor: bool = False) -> None:
        await bf.write_frame(writer, bf.MessageType.OUTBOX_ACK, seq_id, cbor_dumps(body) if use_cbor else _json_bytes(body))

    async def _accept_client(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        task = asyncio.current_task()
        if task is not None:
            self._tasks.add(task)
        try:
            await self._session_loop(reader, writer)
        finally:
            writer.close()
            try:
                await writer.wait_closed()
            except OSError:
                pass
            self._tasks.discard(task) if task is not None else None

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
                ok = self.config.allow_unauthenticated or bf.verify_auth_token(self.config.auth_token, _extract_hello_token(frame.payload))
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
            use_cbor = _is_cbor_map(frame.payload)
            try:
                params, use_cbor = _decode_control_payload(frame.payload)
                digests = self.telegram.pull_digests(int(params.get("since_message_id", 0)), int(params.get("limit", 16)))
            except (UnicodeDecodeError, json.JSONDecodeError, CborError, ValueError) as exc:
                await self._send_ack(writer, frame.seq_id, {"ok": False, "error": "bad_request", "detail": str(exc)}, use_cbor=use_cbor)
                return
            for digest in digests:
                await bf.write_frame(writer, bf.MessageType.TELEGRAM_DIGEST, frame.seq_id, bf.encode_telegram_digest(digest))
            await self._send_ack(writer, frame.seq_id, {"ok": True, "op": "tg_pull_digests", "count": len(digests)}, use_cbor=use_cbor)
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

    async def _handle_ai(self, writer: asyncio.StreamWriter, session_id: str, seq_id: int,
                         request_id: int, prompt: str, model: str = "") -> None:
        try:
            chunks = self.ai_proxy.stream_completion(session_id, request_id, prompt, model=model)
        except TokenBudgetExceededError as exc:
            await self._send_ack(writer, seq_id, {"ok": False, "error": "token_budget_exceeded", "request_id": request_id, "detail": str(exc)})
            return
        except AiProxyError as exc:
            await self._send_ack(writer, seq_id, {"ok": False, "error": "ai_error", "detail": str(exc)})
            return
        for chunk in chunks:
            await bf.write_frame(writer, bf.MessageType.AI_CHUNK, seq_id, bf.encode_ai_chunk(chunk))

    async def _handle_backup_chunk(self, writer: asyncio.StreamWriter, frame: bf.BridgeFrame) -> None:
        try:
            msg = bf.decode_backup_chunk(frame.payload)
            digest, stored_new, completed = self.backup_store.ingest_wire_chunk(
                msg.snapshot_id, msg.chunk_index, msg.total_chunks, msg.plaintext_bytes, msg.ciphertext
            )
            resp: dict[str, Any] = {"ok": True, "op": "backup_chunk", "snapshot_id": msg.snapshot_id,
                                    "chunk_index": msg.chunk_index, "sha256": digest, "stored_new": stored_new, "completed": completed}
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
            await (self._send_ack(writer, frame.seq_id, {"ok": False, "error": "bad_request", "detail": str(exc)}, use_cbor=True)
                   if is_cbor else bf.write_frame(writer, bf.MessageType.OUTBOX_ACK, frame.seq_id, frame.payload[:8]))
            return
        op = req.get("op")
        try:
            if op == "tg_list_folders":
                out: dict[str, Any] = {"ok": True, "folders": [asdict(f) for f in self.telegram.list_folders()]}
            elif op == "tg_list_dialogs":
                fid = req.get("folder_id")
                out = {"ok": True, "dialogs": [asdict(d) for d in self.telegram.list_dialogs(int(fid) if fid is not None else None)]}
            elif op == "tg_send":
                out = {"ok": True, "op": "tg_send", "receipt": asdict(self.telegram.send_message(int(req["dialog_id"]), str(req["text"]), str(req.get("client_msg_id", ""))))}
            elif op == "tg_media_preview":
                blob = self.telegram.fetch_media_preview(int(req["dialog_id"]), int(req["message_id"]))
                img = transcode_to_rgb565(blob.data, source_format=blob.source_format)
                out = {"ok": True, "op": "tg_media_preview", "width": img.width, "height": img.height,
                       "source_format": img.source_format, "byte_len": len(img.rgb565_le), "sha256": hashlib.sha256(img.rgb565_le).hexdigest()}
            elif op == "ai_complete":
                await self._handle_ai(writer, session_id, frame.seq_id, int(req.get("request_id", 1)), str(req.get("prompt", "")), str(req.get("model", "")))
                return
            elif op == "backup_diff":
                out = {"ok": True, "op": "backup_diff", "missing": self.backup_store.diff_missing_chunks(list(req.get("hashes", [])))}
            elif op == "backup_list_snapshots":
                out = {"ok": True, "op": "backup_list_snapshots", "snapshots": self.backup_store.list_snapshots()}
            else:
                await bf.write_frame(writer, bf.MessageType.OUTBOX_ACK, frame.seq_id, frame.payload[:8])
                return
        except (KeyError, ValueError, TypeError, TranscodeError) as exc:
            out = {"ok": False, "error": "bad_request", "detail": str(exc)}
        await self._send_ack(writer, frame.seq_id, out, use_cbor=use_cbor)


async def _run_server_cli(args: argparse.Namespace) -> int:
    cfg = BridgeServerConfig(args.host, args.port, args.cert, args.key, args.ca_cert or None,
                             args.token or None, args.allow_unauthenticated, args.data_dir, args.max_ai_tokens)
    server = CompanionBridgeServer(cfg)
    await server.start()
    stop_event = asyncio.Event()
    for sig in (signal.SIGINT, signal.SIGTERM):
        try:
            asyncio.get_running_loop().add_signal_handler(sig, stop_event.set)
        except NotImplementedError:
            pass
    print(f"gearbox-bridge TLS 1.3 listening on {cfg.host}:{server.bound_port}", flush=True)
    await stop_event.wait()
    await server.stop()
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Gearbox6 TLS 1.3 companion bridge server")
    for flag in ("--selftest", "--emit-golden", "--encode-frame", "--decode-frame", "--allow-unauthenticated"):
        parser.add_argument(flag, action="store_true")
    parser.add_argument("--msg-type", type=int, default=int(bf.MessageType.PING))
    parser.add_argument("--seq-id", type=int, default=0)
    for flag in ("--payload-hex", "--frame-hex", "--cert", "--key", "--ca-cert", "--token"):
        parser.add_argument(flag, default="")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8443)
    parser.add_argument("--data-dir", default="./bridge_data")
    parser.add_argument("--max-ai-tokens", type=int, default=DEFAULT_SESSION_TOKEN_BUDGET)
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
    if args.cert and args.key:
        return asyncio.run(_run_server_cli(args))
    parser.print_help()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
