import asyncio
import hashlib
import io
from uuid import uuid4

import httpx
import pytest
from fastapi.testclient import TestClient
from PIL import Image

from server.app import main
from server.app.security import SolveGate

TOKEN = "test-client-token"
AUTH = {"Authorization": f"Bearer {TOKEN}"}


def make_png(size=(2, 2)):
    buffer = io.BytesIO()
    Image.new("1", size).save(buffer, "PNG")
    return buffer.getvalue()


@pytest.fixture
def api(tmp_path, monkeypatch):
    token_file = tmp_path / "tokens"
    token_file.write_text(hashlib.sha256(TOKEN.encode()).hexdigest() + "\n", encoding="ascii")
    monkeypatch.setenv("TOKEN_FILE", str(token_file))
    monkeypatch.setattr(main, "gate", SolveGate(capacity=2))
    return TestClient(main.app), token_file


def upload(client, image=None, *, auth=AUTH, **overrides):
    fields = {"mode": "short", "language": "ru", "request_id": str(uuid4()).upper()}
    fields.update(overrides)
    files = {"image": ("image.png", make_png() if image is None else image, "image/png")}
    return client.post("/api/v1/solve", headers=auth, data=fields, files=files), fields


def test_health(api):
    client, _ = api
    response = client.get("/api/v1/health")
    assert response.status_code == 200
    assert response.json() == {"status": "ok", "version": "1.0"}


def test_solve_preserves_request_id_and_logs_fingerprints(api, monkeypatch, caplog):
    messages = []
    monkeypatch.setattr(main.audit_log, "info", messages.append)
    client, _ = api
    image = make_png()
    tasks = [{"number": 1, "solution": "3x = 126", "answer": "42"}]

    async def provider(data, mode, language):
        assert (data, mode, language) == (image, "short", "ru")
        return tasks

    monkeypatch.setattr(main, "solve", provider)
    response, fields = upload(client, image)
    assert response.status_code == 200
    result = response.json()
    assert result["status"] == "success"
    assert result["request_id"] == fields["request_id"]
    assert result["tasks"] == tasks
    assert type(result["processing_time_ms"]) is int
    assert len(messages) == 1
    log = messages[0]
    assert fields["request_id"] in log
    assert hashlib.sha256(image).hexdigest() in log
    assert hashlib.sha256(b'[{"answer":"42","number":1,"solution":"3x = 126"}]').hexdigest() in log
    assert "3x = 126" not in log and '"answer":"42"' not in log
    assert result["processing_time_ms"] >= 0


def test_revocation_is_immediate(api):
    client, token_file = api
    response, _ = upload(client, auth={})
    assert response.status_code == 401
    assert response.json()["request_id"] == ""
    response, fields = upload(client, mode="invalid")
    assert response.status_code == 400
    assert response.json()["request_id"] == fields["request_id"]
    token_file.write_text("", encoding="ascii")
    assert upload(client, mode="invalid")[0].status_code == 401


@pytest.mark.parametrize("image", [b"not an image", make_png()[:40], make_png((5001, 2000))])
def test_bad_png(api, image):
    response, fields = upload(api[0], image)
    assert response.status_code == 400
    assert response.json()["error_code"] == "invalid_image"
    assert response.json()["request_id"] == fields["request_id"]


def test_image_limit_with_chunked_upload(api):
    def body():
        yield (b'--boundary\r\nContent-Disposition: form-data; name="image"; filename="image.png"\r\n'
               b'Content-Type: image/png\r\n\r\n')
        yield b"x" * (main.MAX_IMAGE + 1)
        yield b"\r\n--boundary--\r\n"

    response = api[0].post("/api/v1/solve", headers={
        **AUTH, "Content-Type": "multipart/form-data; boundary=boundary",
    }, content=body())
    assert response.status_code == 413


def test_rejects_truncated_multipart(api):
    response = api[0].post("/api/v1/solve", headers={
        **AUTH, "Content-Type": "multipart/form-data; boundary=boundary",
    }, content=b'--boundary\r\nContent-Disposition: form-data; name="mode"\r\n\r\nshort')
    assert response.status_code == 400


def test_upload_timeout_releases_gate(api, monkeypatch):
    monkeypatch.setattr(main, "UPLOAD_TIMEOUT", 0.01)

    async def stalled_upload():
        yield b"--boundary\r\n"
        await asyncio.sleep(10)

    async def request():
        transport = httpx.ASGITransport(app=main.app)
        async with httpx.AsyncClient(transport=transport, base_url="http://test") as client:
            return await client.post("/api/v1/solve", headers={
                **AUTH, "Content-Type": "multipart/form-data; boundary=boundary",
            }, content=stalled_upload())

    response = asyncio.run(request())
    assert response.status_code == 400
    assert response.json()["error_code"] == "upload_timeout"
    assert not main.gate.busy


def test_single_active_request_without_local_quotas(api, monkeypatch):
    assert main.gate.acquire()
    assert main.gate.acquire()
    response, _ = upload(api[0])
    assert response.status_code == 503
    assert response.json()["error_code"] == "SERVER_BUSY"
    main.gate.release()
    main.gate.release()

    async def provider(*args):
        return [{"number": 1, "solution": "", "answer": "5"}]

    monkeypatch.setattr(main, "solve", provider)
    for _ in range(25):
        assert upload(api[0])[0].status_code == 200


def test_gemini_retry(api, monkeypatch):
    async def provider(*args):
        raise main.ProviderError("GEMINI_RPM", 23)

    monkeypatch.setattr(main, "solve", provider)
    response, fields = upload(api[0])
    assert response.status_code == 429
    assert response.headers["retry-after"] == "23"
    assert "23 с." in response.json()["message"]
    assert fields["request_id"] == response.json()["request_id"]


@pytest.mark.parametrize("code, status", [
    ("GEMINI_UNAVAILABLE", 503),
    ("MODEL_TIMEOUT", 504), ("RATE_LIMIT", 429), ("NO_TASKS", 200), ("MODEL_ERROR", 502),
])
def test_provider_error(api, monkeypatch, code, status):
    async def provider(*args):
        raise main.ProviderError(code)

    monkeypatch.setattr(main, "solve", provider)
    response, fields = upload(api[0], language="en")
    assert response.status_code == status
    assert response.json()["error_code"] == code
    assert response.json()["request_id"] == fields["request_id"]


@pytest.mark.parametrize("errors, expected, calls", [
    (["GEMINI_UNAVAILABLE"], 200, 2),
    (["GEMINI_UNAVAILABLE", "GEMINI_UNAVAILABLE"], 503, 2),
    (["RATE_LIMIT"], 429, 1),
    (["MODEL_TIMEOUT"], 504, 1),
])
def test_transient_google_error(api, monkeypatch, errors, expected, calls):
    attempts = []

    async def provider(*args):
        attempts.append(args)
        if errors:
            raise main.ProviderError(errors.pop(0))
        return [{"number": 1, "solution": "", "answer": "5"}]

    monkeypatch.setattr(main, "solve", provider)
    monkeypatch.setattr(main, "RETRY_DELAY", 0)
    response, fields = upload(api[0])
    assert response.status_code == expected
    assert response.json()["request_id"] == fields["request_id"]
    assert len(attempts) == calls
    assert attempts[0] == attempts[-1]
    assert not main.gate.busy


def test_long_retry_after(api, monkeypatch):
    async def provider(*args):
        raise main.ProviderError("GEMINI_UNAVAILABLE", 60)

    monkeypatch.setattr(main, "solve", provider)
    response, _ = upload(api[0])
    assert response.status_code == 503
    assert response.headers["retry-after"] == "60"


def test_disconnect_during_retry(monkeypatch):
    from unittest.mock import AsyncMock
    request = AsyncMock()
    request.is_disconnected.side_effect = [False, True]
    provider = AsyncMock(side_effect=main.ProviderError("GEMINI_UNAVAILABLE"))
    monkeypatch.setattr(main, "solve", provider)
    monkeypatch.setattr(main, "RETRY_DELAY", 0)
    fields = main.SolveFields(mode="short", language="ru", request_id=str(uuid4()))
    with pytest.raises(main.ProviderError):
        asyncio.run(main.solve_with_retry(request, b"", fields))
    assert provider.await_count == 1


def test_two_overlapping_requests_and_third_rejected(api, monkeypatch):
    async def exercise():
        both_started = asyncio.Event()
        release = asyncio.Event()
        started = 0

        async def provider(*args):
            nonlocal started
            started += 1
            if started == 2:
                both_started.set()
            await release.wait()
            return [{"number": 1, "solution": "", "answer": "5"}]

        monkeypatch.setattr(main, "solve", provider)
        async with httpx.AsyncClient(
            transport=httpx.ASGITransport(app=main.app), base_url="http://test"
        ) as client:
            async def submit():
                request_id = str(uuid4())
                response = await client.post("/api/v1/solve", headers=AUTH,
                    data={"mode": "short", "language": "ru", "request_id": request_id},
                    files={"image": ("image.png", make_png(), "image/png")})
                return response, request_id

            pending = [asyncio.create_task(submit()) for _ in range(2)]
            try:
                await asyncio.wait_for(both_started.wait(), 5)
                response, _ = await submit()
                assert response.status_code == 503
                assert response.json()["error_code"] == "SERVER_BUSY"
            finally:
                release.set()
                results = await asyncio.gather(*pending)
            for response, request_id in results:
                assert response.status_code == 200
                assert response.json()["request_id"] == request_id
            assert not main.gate.busy

    asyncio.run(exercise())


def test_three_slots_fifo_and_timeout():
    async def exercise():
        gate = SolveGate(capacity=3, queue_size=3, wait_seconds=0.1)
        for _ in range(3):
            assert await gate.wait_for_slot() is None

        queued = [asyncio.create_task(gate.wait_for_slot()) for _ in range(3)]
        await asyncio.sleep(0)
        assert not any(task.done() for task in queued)
        assert await gate.wait_for_slot() == "SERVER_BUSY"

        gate.release()
        assert await queued[0] is None
        assert not queued[1].done()
        queued[1].cancel()
        with pytest.raises(asyncio.CancelledError):
            await queued[1]
        assert await queued[2] == "QUEUE_TIMEOUT"
        assert not gate.waiters

        for _ in range(3):
            gate.release()
        assert not gate.busy

    asyncio.run(exercise())
