#!/usr/bin/env python3
"""Telethon MTProto user-account QR login adapter for gearbox-bridge.

Lazy-imports `telethon` so the core bridge stays zero-dependency when
GBX_TG_API_ID / GBX_TG_API_HASH are not configured.
"""

from __future__ import annotations

import asyncio
from pathlib import Path
import threading
import time
from typing import Any

from bridge_framing import TelegramDigest
from telegram_gateway import (
    FLAG_OUTGOING,
    MAX_MEDIA_BYTES,
    MediaPreviewBlob,
    SendReceipt,
    TelegramAuthState,
    TelegramDialogInfo,
    TelegramFolderInfo,
    TelegramGateway,
    _sniff_media_format,
)


class TelethonTelegramGateway(TelegramGateway):
    """Real Telegram user-account gateway via Telethon with `qr_login()` support."""

    def __init__(
        self,
        api_id: int,
        api_hash: str,
        session_path: str | Path,
        *,
        timeout_sec: float = 15.0,
    ) -> None:
        self._api_id = int(api_id)
        self._api_hash = str(api_hash)
        self._session_path = str(session_path)
        self._timeout_sec = timeout_sec
        self._loop = asyncio.new_event_loop()
        self._thread = threading.Thread(target=self._run_loop, name="gbx-telethon", daemon=True)
        self._thread.start()
        self._client: Any = None
        self._qr: Any = None
        self._qr_expires_at = 0
        self._auth_state = TelegramAuthState(state="unauthenticated", mode="telethon")
        self._sent_receipts: dict[str, SendReceipt] = {}
        self._lock = threading.Lock()

    def _run_loop(self) -> None:
        asyncio.set_event_loop(self._loop)
        self._loop.run_forever()

    def _run_coro(self, coro: Any) -> Any:
        fut = asyncio.run_coroutine_threadsafe(coro, self._loop)
        return fut.result(timeout=self._timeout_sec)

    async def _ensure_client(self) -> Any:
        if self._client is None:
            from telethon import TelegramClient  # type: ignore[import-not-found]

            self._client = TelegramClient(self._session_path, self._api_id, self._api_hash)
        if not self._client.is_connected():
            await self._client.connect()
        return self._client

    async def _account_label(self, client: Any) -> str:
        me = await client.get_me()
        if me is None:
            return ""
        name = (getattr(me, "first_name", "") or "").strip()
        user = (getattr(me, "username", "") or "").strip()
        return name or (f"@{user}" if user else str(getattr(me, "id", "")))

    async def _auth_status_async(self) -> TelegramAuthState:
        client = await self._ensure_client()
        if await client.is_user_authorized():
            acct = await self._account_label(client)
            self._qr = None
            return TelegramAuthState(state="authorized", mode="telethon", account=acct)
        if self._qr is not None and self._auth_state.state == "qr_pending":
            return self._auth_state
        if self._auth_state.state == "2fa_required":
            return self._auth_state
        return TelegramAuthState(state="unauthenticated", mode="telethon")

    async def _start_qr_async(self) -> TelegramAuthState:
        client = await self._ensure_client()
        if await client.is_user_authorized():
            acct = await self._account_label(client)
            return TelegramAuthState(state="authorized", mode="telethon", account=acct)
        self._qr = await client.qr_login()
        exp = getattr(self._qr, "expires", None)
        self._qr_expires_at = int(exp.timestamp()) if exp is not None else int(time.time()) + 30
        return TelegramAuthState(
            state="qr_pending",
            mode="telethon",
            qr_url=str(self._qr.url),
            expires_at=self._qr_expires_at,
        )

    async def _poll_qr_async(self) -> TelegramAuthState:
        from telethon.errors import SessionPasswordNeededError  # type: ignore[import-not-found]

        client = await self._ensure_client()
        if await client.is_user_authorized():
            acct = await self._account_label(client)
            self._qr = None
            return TelegramAuthState(state="authorized", mode="telethon", account=acct)
        if self._auth_state.state == "2fa_required":
            return self._auth_state
        if self._qr is None:
            return await self._start_qr_async()
        try:
            await self._qr.wait(timeout=0.05)
        except SessionPasswordNeededError:
            self._qr = None
            return TelegramAuthState(state="2fa_required", mode="telethon")
        except asyncio.TimeoutError:
            if time.time() >= self._qr_expires_at:
                await self._qr.recreate()
                exp = getattr(self._qr, "expires", None)
                self._qr_expires_at = int(exp.timestamp()) if exp is not None else int(time.time()) + 30
            return TelegramAuthState(
                state="qr_pending",
                mode="telethon",
                qr_url=str(self._qr.url),
                expires_at=self._qr_expires_at,
            )
        acct = await self._account_label(client)
        self._qr = None
        return TelegramAuthState(state="authorized", mode="telethon", account=acct)

    async def _submit_2fa_async(self, password: str) -> TelegramAuthState:
        from telethon.errors import PasswordHashInvalidError  # type: ignore[import-not-found]

        client = await self._ensure_client()
        try:
            await client.sign_in(password=password)
        except PasswordHashInvalidError:
            return TelegramAuthState(state="2fa_required", mode="telethon", error="wrong_password")
        acct = await self._account_label(client)
        return TelegramAuthState(state="authorized", mode="telethon", account=acct)

    async def _logout_async(self) -> TelegramAuthState:
        client = await self._ensure_client()
        if await client.is_user_authorized():
            await client.log_out()
        self._qr = None
        return TelegramAuthState(state="unauthenticated", mode="telethon")

    def auth_status(self) -> TelegramAuthState:
        try:
            st = self._run_coro(self._auth_status_async())
        except Exception as exc:
            st = TelegramAuthState(state="error", mode="telethon", error=str(exc)[:38])
        with self._lock:
            self._auth_state = st
        return st

    def start_qr_login(self) -> TelegramAuthState:
        try:
            st = self._run_coro(self._start_qr_async())
        except Exception as exc:
            st = TelegramAuthState(state="error", mode="telethon", error=str(exc)[:38])
        with self._lock:
            self._auth_state = st
        return st

    def poll_qr_login(self) -> TelegramAuthState:
        try:
            st = self._run_coro(self._poll_qr_async())
        except Exception as exc:
            st = TelegramAuthState(state="error", mode="telethon", error=str(exc)[:38])
        with self._lock:
            self._auth_state = st
        return st

    def submit_2fa_password(self, password: str) -> TelegramAuthState:
        try:
            st = self._run_coro(self._submit_2fa_async(password))
        except Exception as exc:
            st = TelegramAuthState(state="error", mode="telethon", error=str(exc)[:38])
        with self._lock:
            self._auth_state = st
        return st

    def logout(self) -> TelegramAuthState:
        try:
            st = self._run_coro(self._logout_async())
        except Exception as exc:
            st = TelegramAuthState(state="error", mode="telethon", error=str(exc)[:38])
        with self._lock:
            self._auth_state = st
        return st

    async def _list_dialogs_async(self) -> list[TelegramDialogInfo]:
        client = await self._ensure_client()
        if not await client.is_user_authorized():
            return []
        out: list[TelegramDialogInfo] = []
        async for dlg in client.iter_dialogs(limit=16):
            last_id = int(getattr(getattr(dlg, "message", None), "id", 0) or 0)
            out.append(
                TelegramDialogInfo(
                    dialog_id=int(dlg.id),
                    title=str(dlg.name or dlg.id)[:63],
                    folder_id=0,
                    unread_count=int(dlg.unread_count or 0),
                    last_message_id=last_id,
                )
            )
        return out

    async def _pull_digests_async(self, since_message_id: int, limit: int) -> list[TelegramDigest]:
        client = await self._ensure_client()
        if not await client.is_user_authorized():
            return []
        items: list[TelegramDigest] = []
        capped = max(1, min(limit, 32))
        async for dlg in client.iter_dialogs(limit=8):
            async for msg in client.iter_messages(dlg.entity, limit=max(1, capped // 2)):
                if int(msg.id) <= since_message_id:
                    continue
                sender = str(dlg.name or "chat")[:63]
                text = str(msg.message or "[media]")[:255]
                ts = int(msg.date.timestamp()) if msg.date is not None else int(time.time())
                flags = FLAG_OUTGOING if getattr(msg, "out", False) else 0
                items.append(TelegramDigest(int(dlg.id), int(msg.id), ts, flags, sender, text))
                if len(items) >= capped:
                    return items
        return items

    async def _send_message_async(self, dialog_id: int, text: str, client_msg_id: str) -> SendReceipt:
        client = await self._ensure_client()
        if not await client.is_user_authorized():
            raise RuntimeError("telegram_unauthenticated")
        msg = await client.send_message(dialog_id, text)
        ts = int(msg.date.timestamp()) if msg.date is not None else int(time.time())
        return SendReceipt(True, dialog_id, int(msg.id), client_msg_id or f"tg-{msg.id}", ts)

    async def _fetch_media_async(self, dialog_id: int, message_id: int) -> MediaPreviewBlob:
        client = await self._ensure_client()
        msg = await client.get_messages(dialog_id, ids=message_id)
        if msg is None or getattr(msg, "media", None) is None:
            raise KeyError(f"no media for dialog={dialog_id} message={message_id}")
        raw = await client.download_media(msg, file=bytes)
        if not raw or len(raw) > MAX_MEDIA_BYTES:
            raise RuntimeError("media missing or exceeds size cap")
        return MediaPreviewBlob(dialog_id, message_id, _sniff_media_format(raw), raw)

    def list_folders(self) -> list[TelegramFolderInfo]:
        dlgs = self.list_dialogs()
        return [TelegramFolderInfo(0, "All", [d.dialog_id for d in dlgs])]

    def list_dialogs(self, folder_id: int | None = None) -> list[TelegramDialogInfo]:
        if folder_id not in (None, 0):
            return []
        return self._run_coro(self._list_dialogs_async())

    def pull_digests(self, since_message_id: int = 0, limit: int = 16) -> list[TelegramDigest]:
        return self._run_coro(self._pull_digests_async(since_message_id, limit))

    def send_message(self, dialog_id: int, text: str, client_msg_id: str = "") -> SendReceipt:
        if client_msg_id and client_msg_id in self._sent_receipts:
            return self._sent_receipts[client_msg_id]
        if not text:
            raise ValueError("message text must not be empty")
        rcpt = self._run_coro(self._send_message_async(dialog_id, text, client_msg_id))
        if client_msg_id:
            self._sent_receipts[client_msg_id] = rcpt
        return rcpt

    def fetch_media_preview(self, dialog_id: int, message_id: int) -> MediaPreviewBlob:
        return self._run_coro(self._fetch_media_async(dialog_id, message_id))

    def status(self) -> dict[str, Any]:
        with self._lock:
            st = self._auth_state
        return {"mode": "telethon", "auth_state": st.state, "account": st.account}
