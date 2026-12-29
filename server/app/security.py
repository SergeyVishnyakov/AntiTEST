import asyncio
import hashlib
import hmac
import os
import re
from collections import deque
from pathlib import Path

from starlette.concurrency import run_in_threadpool

TOKEN_PATTERN = re.compile(r"[A-Za-z0-9._~+/-]{1,512}={0,2}\Z")
DIGEST_PATTERN = re.compile(rb"[0-9A-Fa-f]{64}\Z")
MAX_TOKEN_FILE = 64 * 1024


def _allowed_token(digest: bytes) -> bool:
    path = Path(os.environ.get("TOKEN_FILE", "/run/secrets/tokens"))
    try:
        with path.open("rb") as file:
            entries = file.read(MAX_TOKEN_FILE + 1)
    except OSError:
        return False
    if len(entries) > MAX_TOKEN_FILE:
        return False
    matched = False
    for entry in entries.splitlines():
        entry = entry.strip()
        if DIGEST_PATTERN.fullmatch(entry):
            matched |= hmac.compare_digest(digest, entry.lower())
    return matched


async def authenticate(authorization: str) -> bytes | None:
    scheme, _, token = authorization.partition(" ")
    if scheme.lower() != "bearer" or not TOKEN_PATTERN.fullmatch(token):
        return None
    digest = hashlib.sha256(token.encode("ascii")).hexdigest().encode("ascii")
    if await run_in_threadpool(_allowed_token, digest):
        return digest
    return None


class SolveGate:
    # Single event loop, no await between check and acquisition.
    def __init__(self, capacity: int, queue_size: int = 0, wait_seconds: float = 0):
        self.capacity = capacity
        self.active = 0
        self.queue_size = queue_size
        self.wait_seconds = wait_seconds
        self.waiters: deque[asyncio.Future] = deque()

    @property
    def busy(self) -> bool:
        return self.active > 0

    def acquire(self) -> bool:
        if self.active >= self.capacity:
            return False
        self.active += 1
        return True

    def release(self) -> None:
        while self.waiters:
            waiter = self.waiters.popleft()
            if not waiter.done():
                # The next request inherits this slot.
                waiter.set_result(None)
                return
        self.active -= 1

    async def wait_for_slot(self) -> str | None:
        if self.acquire():
            return None
        if len(self.waiters) >= self.queue_size:
            return "SERVER_BUSY"
        waiter = asyncio.get_running_loop().create_future()
        self.waiters.append(waiter)
        try:
            async with asyncio.timeout(self.wait_seconds):
                await waiter
        except (TimeoutError, asyncio.CancelledError) as error:
            if waiter in self.waiters:
                self.waiters.remove(waiter)
            elif not waiter.cancelled():
                self.release()
            if isinstance(error, TimeoutError):
                return "QUEUE_TIMEOUT"
            raise
        return None
