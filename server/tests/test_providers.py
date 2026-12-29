import asyncio
import pytest
from server.app import providers as p


@pytest.mark.parametrize("quota, code, wait", [
    ("GenerateRequestsPerMinutePerProjectPerModel-FreeTier", "GEMINI_RPM", 8),
    ("GenerateContentInputTokensPerModelPerMinute-FreeTier", "GEMINI_TPM", 8),
    ("GenerateRequestsPerDayPerProjectPerModel-FreeTier", "GEMINI_DAILY", None),
    ("other", "RATE_LIMIT", 8),
])
def test_gemini_limits(quota, code, wait):
    response = p.httpx.Response(429, json={"error": {"details": [
        {"@type": "type.googleapis.com/google.rpc.RetryInfo", "retryDelay": "7.4s"},
        {"@type": "type.googleapis.com/google.rpc.QuotaFailure", "violations": [{"quotaId": quota}]},
    ]}})
    error = p.gemini_limit(response)
    assert (error.code, error.retry_after) == (code, wait)


def test_non_json_limit():
    assert p.gemini_limit(p.httpx.Response(429, headers={"Retry-After": "17"})).retry_after == 17


@pytest.mark.parametrize("mode", ["short", "answers", "detailed", "check"])
def test_mode(monkeypatch, mode):
    async def fake(image, prompt, model):
        assert "английский" in prompt
        assert (p.PROMPTS / f"{mode}.txt").read_text(encoding="utf-8") in prompt
        return '{"tasks":[{"number":7,"solution":"3x = 15","answer":"5"}]}'
    monkeypatch.setenv("FREE_TIER_CONFIRMED", "yes")
    monkeypatch.setenv("PROVIDER", "fake")
    monkeypatch.setitem(p.PROVIDERS, "fake", fake)
    tasks = asyncio.run(p.solve(b"", mode, "en"))
    assert tasks[0]["solution"] == ("" if mode == "answers" else "3x = 15")


def test_no_billing_confirmation(monkeypatch):
    monkeypatch.delenv("FREE_TIER_CONFIRMED", raising=False)
    with pytest.raises(p.ProviderError):
        asyncio.run(p.solve(b"", "short", "ru"))

@pytest.mark.parametrize("level", ["HIGH", "MEDIUM"])
def test_flash_lite_thinking(tmp_path, monkeypatch, level):
    key = tmp_path / "fake"
    key.write_text("test", encoding="ascii")
    monkeypatch.setenv("GEMINI_KEY_FILE", str(key))
    if level == "HIGH":
        monkeypatch.delenv("THINKING_LEVEL", raising=False)
    else:
        monkeypatch.setenv("THINKING_LEVEL", level.lower())

    async def post(self, url, *, headers, json):
        config = json["generationConfig"]
        assert config["thinkingConfig"]["thinkingLevel"] == level
        assert config["maxOutputTokens"] == 8192
        return p.httpx.Response(200, request=p.httpx.Request("POST", url), json={
            "candidates": [{"finishReason": "STOP", "content": {
                "parts": [{"text": "hidden", "thought": True}, {"text": "ok"}]}}]})

    monkeypatch.setattr(p.httpx.AsyncClient, "post", post)
    assert asyncio.run(p.gemini(b"test", "test", "gemini-3.5-flash-lite")) == "ok"
