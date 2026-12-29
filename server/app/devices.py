"""Owner-issued enrollment codes and revocable per-device credentials."""
import hashlib
import os
import secrets
import sqlite3
import time
from collections import deque

from fastapi import Request
from fastapi.responses import JSONResponse
from starlette.concurrency import run_in_threadpool


def database():
    db = sqlite3.connect(os.getenv('DEVICE_DB', '/srv/data/devices.sqlite'), timeout=5)
    db.execute('CREATE TABLE IF NOT EXISTS invites (digest TEXT PRIMARY KEY, expires REAL NOT NULL)')
    db.execute('CREATE TABLE IF NOT EXISTS devices (id TEXT PRIMARY KEY, digest TEXT UNIQUE NOT NULL, created REAL NOT NULL)')
    return db


def digest(value):
    return hashlib.sha256(value.encode('utf-8')).hexdigest()


def issue():
    code = secrets.token_urlsafe(24)
    with database() as db:
        db.execute('DELETE FROM invites WHERE expires < ?', (time.time(),))
        db.execute('INSERT INTO invites VALUES (?, ?)', (digest(code), time.time() + 86400))
    return code


def exchange(code):
    token = secrets.token_urlsafe(32)
    identifier = secrets.token_hex(8)
    with database() as db:
        db.execute('BEGIN IMMEDIATE')
        removed = db.execute('DELETE FROM invites WHERE digest = ? AND expires > ?', (digest(code), time.time()))
        if removed.rowcount != 1:
            return None
        db.execute('INSERT INTO devices VALUES (?, ?, ?)', (identifier, digest(token), time.time()))
    return {'device_id': identifier, 'token': token}


def allowed(authorization):
    scheme, _, token = authorization.partition(' ')
    if scheme.lower() != 'bearer' or not 1 <= len(token) <= 512:
        return False
    with database() as db:
        return db.execute('SELECT 1 FROM devices WHERE digest = ?', (digest(token),)).fetchone() is not None


attempts = deque()


async def register(request: Request):
    now = time.monotonic()
    while attempts and now - attempts[0] >= 60:
        attempts.popleft()
    if len(attempts) >= 20:
        return JSONResponse({'status': 'error'}, status_code=429, headers={'Retry-After': '60'})
    attempts.append(now)
    try:
        import asyncio
        async with asyncio.timeout(5):
            body = bytearray()
            async for chunk in request.stream():
                body.extend(chunk)
                if len(body) > 1024:
                    return JSONResponse({'status': 'error'}, status_code=413)
        import json
        code = json.loads(body)['code']
        if not isinstance(code, str) or not 20 <= len(code) <= 128:
            raise ValueError()
        result = await run_in_threadpool(exchange, code)
        return JSONResponse(result or {'status': 'error'}, status_code=200 if result else 403,
                            headers={'Cache-Control': 'no-store'})
    except (ValueError, KeyError, TypeError, TimeoutError):
        return JSONResponse({'status': 'error'}, status_code=400)


if __name__ == '__main__':
    import sys
    action = sys.argv[1] if len(sys.argv) > 1 else 'list'
    if action == 'issue':
        if not sys.stdout.isatty():
            raise SystemExit('Use an interactive terminal to issue an enrollment code.')
        print('One-time code (valid 24 hours):', issue())
    elif action == 'list':
        with database() as db:
            for row in db.execute('SELECT id, created FROM devices ORDER BY created'):
                print(*row)
    elif action == 'revoke' and len(sys.argv) == 3:
        with database() as db:
            print('Revoked:', db.execute('DELETE FROM devices WHERE id = ?', (sys.argv[2],)).rowcount)
    else:
        raise SystemExit('Usage: python -m app.devices issue|list|revoke DEVICE_ID')
