#!/usr/bin/env python3
"""AI proxy service for gearbox-bridge.

Supports configurable OpenAI-compatible HTTP SSE streaming endpoints
(GBX_AI_API_URL / GBX_AI_API_KEY), a deterministic offline mock streaming
provider, and per-session token budget enforcement.
"""

from __future__ import annotations

from abc import ABC, abstractmethod
from collections.abc import Iterator
import json
import os
import urllib.error
import urllib.request

from bridge_framing import AiChunk

DEFAULT_SESSION_TOKEN_BUDGET = 256
MAX_PROMPT_CHARS = 2048
MAX_TOKEN_CHUNK_BYTES = 511


class AiProxyError(RuntimeError):
    """Raised when an AI completion request fails."""


class TokenBudgetExceededError(AiProxyError):
    """Raised when a session exceeds its configured token budget."""


class TokenBudgetTracker:
    """Tracks cumulative token usage per client session."""

    def __init__(self, max_tokens_per_session: int = DEFAULT_SESSION_TOKEN_BUDGET) -> None:
        if max_tokens_per_session < 1:
            raise ValueError("max_tokens_per_session must be >= 1")
        self._limit = max_tokens_per_session
        self._used: dict[str, int] = {}

    @property
    def limit(self) -> int:
        return self._limit

    def used(self, session_id: str) -> int:
        return self._used.get(session_id, 0)

    def remaining(self, session_id: str) -> int:
        return max(0, self._limit - self.used(session_id))

    def consume(self, session_id: str, tokens: int) -> int:
        if tokens < 0:
            raise ValueError("token count must be non-negative")
        new_total = self.used(session_id) + tokens
        if new_total > self._limit:
            raise TokenBudgetExceededError(
                f"session {session_id} token budget exceeded ({new_total} > {self._limit})"
            )
        self._used[session_id] = new_total
        return self._limit - new_total


def estimate_tokens(text: str) -> int:
    """Lightweight whitespace/length token estimator (zero external deps)."""
    stripped = text.strip()
    if not stripped:
        return 0
    return max(1, len(stripped.split()))


def _truncate_utf8(text: str, max_bytes: int = MAX_TOKEN_CHUNK_BYTES) -> str:
    raw = text.encode("utf-8")
    if len(raw) <= max_bytes:
        return text
    return raw[:max_bytes].decode("utf-8", errors="ignore")


class AiProvider(ABC):
    """Abstract streaming AI completion provider."""

    @abstractmethod
    def stream_tokens(self, prompt: str, model: str = "") -> Iterator[str]:
        raise NotImplementedError


class UnavailableAiProvider(AiProvider):
    def stream_tokens(self, prompt: str, model: str = "") -> Iterator[str]:
        raise AiProxyError("AI provider unavailable")


class MockAiProvider(AiProvider):
    """Deterministic offline streaming provider for tests and air-gapped use."""

    def stream_tokens(self, prompt: str, model: str = "") -> Iterator[str]:
        _ = model
        summary = " ".join(prompt.strip().split()[:6]) or "ready"
        tokens = ["Gearbox6 ", "offline ", "reply: ", f"{summary}."]
        for tok in tokens:
            yield tok


class OpenAiSseProvider(AiProvider):
    """OpenAI-compatible HTTP SSE streaming provider using stdlib urllib."""

    def __init__(
        self,
        api_url: str,
        api_key: str,
        default_model: str = "gpt-4o-mini",
        timeout_sec: float = 30.0,
    ) -> None:
        if not api_url:
            raise ValueError("api_url must be non-empty")
        self._api_url = api_url
        self._api_key = api_key
        self._default_model = default_model
        self._timeout_sec = timeout_sec

    def stream_tokens(self, prompt: str, model: str = "") -> Iterator[str]:
        body = json.dumps(
            {
                "model": self._default_model if model in ("local-fast", "cloud-balanced", "cloud-reasoning") else model or self._default_model,
                "stream": True,
                "messages": [{"role": "user", "content": prompt}],
            }
        ).encode("utf-8")
        headers = {
            "Content-Type": "application/json",
            "Accept": "text/event-stream",
        }
        if self._api_key:
            headers["Authorization"] = f"Bearer {self._api_key}"
        req = urllib.request.Request(self._api_url, data=body, headers=headers, method="POST")
        try:
            with urllib.request.urlopen(req, timeout=self._timeout_sec) as resp:
                for raw_line in resp:
                    line = raw_line.decode("utf-8", errors="replace").strip()
                    if not line.startswith("data:"):
                        continue
                    data = line[5:].strip()
                    if data == "[DONE]":
                        break
                    try:
                        event = json.loads(data)
                    except json.JSONDecodeError:
                        continue
                    choices = event.get("choices")
                    if not isinstance(choices, list) or not choices:
                        continue
                    delta = choices[0].get("delta", {})
                    content = delta.get("content")
                    if isinstance(content, str) and content:
                        yield content
        except urllib.error.HTTPError as exc:
            raise AiProxyError(f"upstream AI HTTP {exc.code}") from exc
        except urllib.error.URLError as exc:
            raise AiProxyError(f"upstream AI connection error: {exc.reason}") from exc


class AiProxyService:
    """Enforces prompt bounds and per-session token budgets over an AiProvider."""

    def __init__(
        self,
        provider: AiProvider | None = None,
        max_tokens_per_session: int = DEFAULT_SESSION_TOKEN_BUDGET,
    ) -> None:
        self._provider = provider if provider is not None else create_default_provider()
        self._budgets = TokenBudgetTracker(max_tokens_per_session)

    @property
    def budgets(self) -> TokenBudgetTracker:
        return self._budgets

    def list_models(self) -> list[dict[str, object]]:
        if isinstance(self._provider, OpenAiSseProvider):
            return [{"id": self._provider._default_model, "provider": "openai_sse", "streaming": True}]
        if isinstance(self._provider, UnavailableAiProvider):
            return []
        return [{"id": "gbx-offline-mock", "provider": "mock", "streaming": True}]

    def status(self) -> dict[str, object]:
        mode = "openai_sse" if isinstance(self._provider, OpenAiSseProvider) else ("mock" if isinstance(self._provider, MockAiProvider) else "unavailable")
        return {
            "mode": mode,
            "max_tokens_per_session": self._budgets.limit,
            "models": [m["id"] for m in self.list_models()],
        }

    def stream_completion(
        self, session_id: str, request_id: int, prompt: str, model: str = ""
    ) -> list[AiChunk]:
        if not prompt.strip():
            raise AiProxyError("prompt must not be empty")
        if len(prompt) > MAX_PROMPT_CHARS:
            raise AiProxyError(f"prompt exceeds {MAX_PROMPT_CHARS} chars")

        prompt_tokens = estimate_tokens(prompt)
        self._budgets.consume(session_id, prompt_tokens)

        emitted: list[str] = []
        for raw_token in self._provider.stream_tokens(prompt, model=model):
            self._budgets.consume(session_id, estimate_tokens(raw_token))
            while raw_token:
                token = _truncate_utf8(raw_token)
                emitted.append(token)
                raw_token = raw_token[len(token):]

        if not emitted:
            raise AiProxyError("Empty response")

        last_idx = len(emitted) - 1
        return [
            AiChunk(request_id, idx, idx == last_idx, text)
            for idx, text in enumerate(emitted)
        ]


def create_default_provider() -> AiProvider:
    """Select OpenAI-compatible SSE provider when GBX_AI_API_URL is configured."""
    url = os.environ.get("GBX_AI_API_URL", "").strip()
    if url:
        api_key = os.environ.get("GBX_AI_API_KEY", "").strip()
        model = os.environ.get("GBX_AI_MODEL", "gpt-4o-mini").strip() or "gpt-4o-mini"
        return OpenAiSseProvider(url, api_key, default_model=model)
    return UnavailableAiProvider()
