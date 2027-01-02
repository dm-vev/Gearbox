#!/usr/bin/env python3
"""RSS 2.0 / Atom 1.0 feed fetcher, readability extractor, and OPML store.

Pure Python stdlib (urllib + xml.etree.ElementTree + html.parser). Persists
subscriptions and parsed bounded RssItem entries into data_dir/rss_state.json.
"""

from __future__ import annotations

from dataclasses import asdict, dataclass
from datetime import datetime, timezone
from email.utils import parsedate_to_datetime
import hashlib
import ipaddress
import json
import os
from pathlib import Path
import re
import secrets
import socket
import time
from typing import Any
import urllib.error
import urllib.parse
import urllib.request
import xml.etree.ElementTree as ET

from bridge_framing import RssItem
from mail_relay import html_to_plain_text, truncate_utf8

MAX_TITLE_BYTES = 127
MAX_URL_BYTES = 191
MAX_SUMMARY_BYTES = 255
MAX_FEED_XML_BYTES = 2 * 1024 * 1024
MAX_REDIRECT_HOPS = 5


class RssFetcherError(ValueError):
    """Raised when an RSS/Atom/OPML operation fails validation or network fetch."""


@dataclass(frozen=True)
class RssFeedInfo:
    feed_id: int
    title: str
    url: str
    category: str
    last_fetched_utc_sec: int = 0


def _local_tag(tag: str) -> str:
    if "}" in tag:
        return tag.split("}", 1)[1].lower()
    return tag.lower()


def _parse_timestamp(raw: str | None) -> int:
    if not raw or not raw.strip():
        return int(time.time())
    text = raw.strip()
    try:
        dt = parsedate_to_datetime(text)
        if dt is not None:
            return max(0, int(dt.timestamp()))
    except (TypeError, ValueError, OverflowError):
        pass
    try:
        iso = text.replace("Z", "+00:00")
        dt = datetime.fromisoformat(iso)
        if dt.tzinfo is None:
            dt = dt.replace(tzinfo=timezone.utc)
        return max(0, int(dt.timestamp()))
    except ValueError:
        return int(time.time())


def _estimate_read_minutes(text: str) -> int:
    words = len(text.split())
    return max(1, min(65535, (words + 199) // 200))


def _stable_article_id(feed_id: int, guid: str, title: str, url: str) -> int:
    key = f"{feed_id}:{guid or url or title}".encode("utf-8", errors="ignore")
    digest = hashlib.sha256(key).digest()
    return int.from_bytes(digest[:8], "big") & 0x7FFFFFFFFFFFFFFF


def _is_public_ip(raw_ip: str) -> bool:
    addr = ipaddress.ip_address(raw_ip)
    if isinstance(addr, ipaddress.IPv6Address) and addr.ipv4_mapped is not None:
        addr = addr.ipv4_mapped
    if (
        addr.is_private
        or addr.is_loopback
        or addr.is_link_local
        or addr.is_multicast
        or addr.is_reserved
        or addr.is_unspecified
        or not addr.is_global
    ):
        return False
    return True


def validate_feed_url(url: str, *, allow_private_hosts: bool = False) -> str:
    """Validate HTTP(S) feed URL and optionally block non-global/SSRF targets."""
    cleaned = url.strip()
    parsed = urllib.parse.urlparse(cleaned)
    if parsed.scheme not in ("http", "https") or not parsed.hostname:
        raise RssFetcherError(f"unsupported or malformed feed URL: {url}")
    if not allow_private_hosts:
        host = parsed.hostname
        try:
            infos = socket.getaddrinfo(
                host,
                parsed.port or (443 if parsed.scheme == "https" else 80),
                type=socket.SOCK_STREAM,
            )
        except OSError as exc:
            raise RssFetcherError(f"cannot resolve feed host {host}: {exc}") from exc
        if not infos:
            raise RssFetcherError(f"feed host resolved no addresses: {host}")
        for info in infos:
            if not _is_public_ip(info[4][0]):
                raise RssFetcherError(f"refusing non-global/private feed address: {host}")
    return cleaned


class _SafeRedirectHandler(urllib.request.HTTPRedirectHandler):
    """Redirect handler that re-validates every hop and enforces a hop limit."""

    def __init__(self, *, allow_private_hosts: bool, max_hops: int = MAX_REDIRECT_HOPS) -> None:
        super().__init__()
        self._allow_private_hosts = allow_private_hosts
        self._max_hops = max_hops
        self._hops = 0

    def redirect_request(
        self,
        req: urllib.request.Request,
        fp: Any,
        code: int,
        msg: str,
        headers: Any,
        newurl: str,
    ) -> urllib.request.Request | None:
        self._hops += 1
        if self._hops > self._max_hops:
            raise RssFetcherError(f"feed exceeded maximum redirect hops ({self._max_hops})")
        safe_url = validate_feed_url(newurl, allow_private_hosts=self._allow_private_hosts)
        return super().redirect_request(req, fp, code, msg, headers, safe_url)


def parse_feed_xml(feed_id: int, xml_bytes: bytes, max_items: int = 32) -> tuple[str, list[RssItem]]:
    """Parse RSS 2.0 or Atom 1.0 XML bytes into (feed_title, list[RssItem])."""
    if len(xml_bytes) > MAX_FEED_XML_BYTES:
        raise RssFetcherError("feed XML exceeds size limit")
    try:
        root = ET.fromstring(xml_bytes)
    except ET.ParseError as exc:
        raise RssFetcherError(f"malformed feed XML: {exc}") from exc

    root_tag = _local_tag(root.tag)
    items: list[RssItem] = []
    feed_title = ""

    if root_tag == "rss" or root_tag == "rdf":
        channel = next((c for c in root if _local_tag(c.tag) == "channel"), root)
        for child in channel:
            if _local_tag(child.tag) == "title" and child.text:
                feed_title = re.sub(r"\s+", " ", child.text).strip()
                break
        item_nodes = [c for c in channel if _local_tag(c.tag) == "item"]
        if not item_nodes:
            item_nodes = [c for c in root if _local_tag(c.tag) == "item"]
        for node in item_nodes[:max_items]:
            fields: dict[str, str] = {}
            for child in node:
                tag = _local_tag(child.tag)
                text = (child.text or "").strip()
                if text and tag not in fields:
                    fields[tag] = text
            title = truncate_utf8(html_to_plain_text(fields.get("title", "(untitled)")), MAX_TITLE_BYTES)
            link = truncate_utf8(fields.get("link", ""), MAX_URL_BYTES)
            raw_body = fields.get("encoded") or fields.get("description") or fields.get("summary") or ""
            plain = html_to_plain_text(raw_body)
            summary = truncate_utf8(plain, MAX_SUMMARY_BYTES)
            pub = _parse_timestamp(fields.get("pubdate") or fields.get("date"))
            art_id = _stable_article_id(feed_id, fields.get("guid", ""), title, link)
            items.append(RssItem(feed_id, art_id, pub, _estimate_read_minutes(plain), title, link, summary))
        return feed_title or f"Feed {feed_id}", items

    if root_tag == "feed":
        for child in root:
            if _local_tag(child.tag) == "title" and child.text:
                feed_title = re.sub(r"\s+", " ", child.text).strip()
                break
        entries = [c for c in root if _local_tag(c.tag) == "entry"]
        for node in entries[:max_items]:
            title_raw = ""
            link = ""
            summary_raw = ""
            pub_raw = ""
            guid = ""
            for child in node:
                tag = _local_tag(child.tag)
                if tag == "title" and child.text:
                    title_raw = child.text
                elif tag == "link":
                    href = child.attrib.get("href", "").strip()
                    rel = child.attrib.get("rel", "alternate")
                    if href and (not link or rel == "alternate"):
                        link = href
                elif tag in ("summary", "content") and (child.text or "").strip():
                    if not summary_raw or tag == "content":
                        summary_raw = child.text or ""
                elif tag in ("published", "updated") and child.text and not pub_raw:
                    pub_raw = child.text
                elif tag == "id" and child.text:
                    guid = child.text.strip()
            title = truncate_utf8(html_to_plain_text(title_raw or "(untitled)"), MAX_TITLE_BYTES)
            link_clean = truncate_utf8(link, MAX_URL_BYTES)
            plain = html_to_plain_text(summary_raw)
            summary = truncate_utf8(plain, MAX_SUMMARY_BYTES)
            pub = _parse_timestamp(pub_raw)
            art_id = _stable_article_id(feed_id, guid, title, link_clean)
            items.append(RssItem(feed_id, art_id, pub, _estimate_read_minutes(plain), title, link_clean, summary))
        return feed_title or f"Feed {feed_id}", items

    raise RssFetcherError(f"unsupported XML root element: {root.tag}")


def _atomic_write_json(path: Path, data: dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(path.suffix + f".tmp.{os.getpid()}.{secrets.token_hex(4)}")
    try:
        tmp.write_text(json.dumps(data, indent=2, ensure_ascii=False), encoding="utf-8")
        os.replace(tmp, path)
    finally:
        if tmp.exists():
            tmp.unlink(missing_ok=True)


class RssFetcherService:
    """Persistent RSS/Atom subscription manager and HTTP feed poller."""

    def __init__(
        self,
        state_path: str | Path | None = None,
        *,
        seed_default_data: bool = False,
        allow_private_hosts: bool = False,
        timeout_sec: float = 10.0,
    ) -> None:
        self._state_path = Path(state_path) if state_path is not None else None
        self._allow_private_hosts = allow_private_hosts
        self._timeout_sec = timeout_sec
        self._feeds: dict[int, RssFeedInfo] = {}
        self._items: list[RssItem] = []
        self._next_feed_id = 1
        self._positions: list[int] = []
        self._next_position = 1
        have_state = self._state_path is not None and self._state_path.is_file()
        if have_state:
            self._load_state()
        elif seed_default_data:
            self._seed_defaults()
        # Migrate old snapshots in insertion order, independent of GUID hashes and timestamps.
        if not self._positions and self._items:
            self._positions = list(range(1, len(self._items) + 1))
            self._next_position = len(self._items) + 1
        if not have_state and seed_default_data:
            self._save_state()

    def _seed_defaults(self) -> None:
        self._feeds = {
            1: RssFeedInfo(1, "Gearbox6 Field Dispatch", "https://gearbox6.local/feed.xml", "System", 1735000000),
        }
        self._items = [
            RssItem(
                1,
                1001,
                1735000300,
                2,
                "Gearbox6 Companion Bridge Online",
                "https://gearbox6.local/posts/bridge-online",
                "RSS 2.0 and Atom 1.0 readability extraction ready for offline handheld sync.",
            ),
            RssItem(
                1,
                1002,
                1735000400,
                1,
                "Обновление протокола синхронизации",
                "https://gearbox6.local/posts/sync-v1",
                "Компактный бинарный транспорт TLS 1.3 экономит заряд батареи T-Deck Plus.",
            ),
        ]
        self._next_feed_id = 2

    def _load_state(self) -> None:
        if self._state_path is None or not self._state_path.is_file():
            return
        try:
            raw = json.loads(self._state_path.read_text(encoding="utf-8"))
            self._next_feed_id = int(raw.get("next_feed_id", 1))
            self._feeds = {int(f["feed_id"]): RssFeedInfo(**f) for f in raw.get("feeds", [])}
            self._items = [RssItem(**item) for item in raw.get("items", [])]
            if "positions" in raw:
                self._next_position = int(raw["next_position"])
                self._positions = [int(p) for p in raw["positions"]]
                if len(self._positions) != len(self._items) or any(
                    left >= right for left, right in zip([0] + self._positions, self._positions + [self._next_position])
                ):
                    raise ValueError("invalid feed positions")
        except (OSError, ValueError, TypeError, KeyError) as exc:
            raise RssFetcherError("Unreadable feed cache") from exc

    def _save_state(self) -> None:
        if self._state_path is None:
            return
        payload = {
            "next_feed_id": self._next_feed_id,
            "feeds": [asdict(f) for f in self._feeds.values()],
            "items": [asdict(i) for i in self._items],
        }
        payload.update(positions=self._positions, next_position=self._next_position)
        _atomic_write_json(self._state_path, payload)

    def list_feeds(self) -> list[RssFeedInfo]:
        return sorted(self._feeds.values(), key=lambda f: f.feed_id)

    def add_feed(self, url: str, title: str = "", category: str = "General") -> RssFeedInfo:
        cleaned = url.strip()
        parsed = urllib.parse.urlparse(cleaned)
        if parsed.scheme not in ("http", "https") or not parsed.hostname:
            raise RssFetcherError(f"invalid feed URL: {url}")
        for existing in self._feeds.values():
            if existing.url == cleaned:
                return existing
        fid = self._next_feed_id
        self._next_feed_id += 1
        info = RssFeedInfo(
            feed_id=fid,
            title=truncate_utf8(title.strip() or parsed.hostname, MAX_TITLE_BYTES),
            url=truncate_utf8(cleaned, MAX_URL_BYTES),
            category=truncate_utf8(category.strip() or "General", 63),
            last_fetched_utc_sec=0,
        )
        self._feeds[fid] = info
        self._save_state()
        return info

    def remove_feed(self, feed_id: int) -> bool:
        if feed_id not in self._feeds:
            return False
        del self._feeds[feed_id]
        self._positions = [p for p, i in zip(self._positions, self._items) if i.feed_id != feed_id]
        self._items = [i for i in self._items if i.feed_id != feed_id]
        self._save_state()
        return True

    def ingest_feed_xml(self, feed_id: int, xml_bytes: bytes) -> int:
        if feed_id not in self._feeds:
            raise RssFetcherError(f"unknown feed_id: {feed_id}")
        title, parsed_items = parse_feed_xml(feed_id, xml_bytes)
        existing_ids = {(i.feed_id, i.article_id) for i in self._items}
        added = 0
        for item in parsed_items:
            key = (item.feed_id, item.article_id)
            if key not in existing_ids:
                self._items.append(item)
                self._positions.append(self._next_position)
                self._next_position += 1
                existing_ids.add(key)
                added += 1
        old = self._feeds[feed_id]
        self._feeds[feed_id] = RssFeedInfo(
            feed_id=old.feed_id,
            title=truncate_utf8(title or old.title, MAX_TITLE_BYTES),
            url=old.url,
            category=old.category,
            last_fetched_utc_sec=int(time.time()),
        )
        self._save_state()
        return added

    def refresh_feed(self, feed_id: int) -> int:
        feed = self._feeds.get(feed_id)
        if feed is None:
            raise RssFetcherError(f"unknown feed_id: {feed_id}")
        url = validate_feed_url(feed.url, allow_private_hosts=self._allow_private_hosts)
        opener = urllib.request.build_opener(
            _SafeRedirectHandler(allow_private_hosts=self._allow_private_hosts)
        )
        req = urllib.request.Request(url, headers={"User-Agent": "Gearbox6-CompanionBridge/1.0"})
        try:
            with opener.open(req, timeout=self._timeout_sec) as resp:
                raw = resp.read(MAX_FEED_XML_BYTES + 1)
        except RssFetcherError:
            raise
        except (urllib.error.URLError, urllib.error.HTTPError, OSError) as exc:
            raise RssFetcherError(f"failed fetching feed {feed_id}: {exc}") from exc
        if len(raw) > MAX_FEED_XML_BYTES:
            raise RssFetcherError("feed response exceeds size limit")
        return self.ingest_feed_xml(feed_id, raw)

    def refresh_all(self) -> dict[str, int]:
        refreshed = 0
        added = 0
        errors = 0
        for fid in list(self._feeds.keys()):
            try:
                added += self.refresh_feed(fid)
                refreshed += 1
            except RssFetcherError:
                errors += 1
        return {"refreshed": refreshed, "added": added, "errors": errors}

    def pull_page(self, after: int, limit: int) -> tuple[list[RssItem], int]:
        if not 0 <= after < self._next_position:
            raise RssFetcherError("invalid RSS cursor")
        page = [(p, item) for p, item in zip(self._positions, self._items) if p > after][:max(0, min(limit, 64))]
        return [item for _, item in page], page[-1][0] if page else after

    def pull_items(
        self, feed_id: int | None = None, since_article_id: int = 0, limit: int = 16
    ) -> list[RssItem]:
        capped = max(0, min(limit, 64))
        items = [
            i
            for i in self._items
            if (feed_id is None or i.feed_id == feed_id) and i.article_id > since_article_id
        ]
        items.sort(key=lambda i: (i.published_utc_sec, i.article_id))
        return items[-capped:] if capped else []

    def import_opml(self, opml_xml: str) -> int:
        try:
            root = ET.fromstring(opml_xml.encode("utf-8"))
        except ET.ParseError as exc:
            raise RssFetcherError(f"malformed OPML XML: {exc}") from exc
        if _local_tag(root.tag) != "opml":
            raise RssFetcherError("OPML root must be <opml>")
        added = 0
        before = len(self._feeds)

        def _walk(node: ET.Element, category: str) -> None:
            for child in node:
                if _local_tag(child.tag) != "outline":
                    _walk(child, category)
                    continue
                xml_url = (child.attrib.get("xmlUrl") or child.attrib.get("xmlurl") or "").strip()
                title = (child.attrib.get("title") or child.attrib.get("text") or "").strip()
                if xml_url:
                    self.add_feed(xml_url, title=title, category=category)
                else:
                    _walk(child, title or category)

        _walk(root, "Imported")
        added = len(self._feeds) - before
        return added

    def export_opml(self) -> str:
        opml = ET.Element("opml", {"version": "2.0"})
        head = ET.SubElement(opml, "head")
        title = ET.SubElement(head, "title")
        title.text = "Gearbox6 Companion Subscriptions"
        body = ET.SubElement(opml, "body")
        for feed in self.list_feeds():
            ET.SubElement(
                body,
                "outline",
                {
                    "type": "rss",
                    "text": feed.title,
                    "title": feed.title,
                    "xmlUrl": feed.url,
                    "category": feed.category,
                },
            )
        return ET.tostring(opml, encoding="unicode", xml_declaration=True)

    def status(self) -> dict[str, Any]:
        return {
            "feeds": len(self._feeds),
            "items": len(self._items),
        }
