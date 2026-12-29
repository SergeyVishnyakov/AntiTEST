import asyncio
import base64
import os
import re
import math
from pathlib import Path

import httpx
from pydantic import BaseModel, ConfigDict, Field

PROMPTS = Path(__file__).with_name("prompts")


class ProviderError(Exception):
    def __init__(self, code="MODEL_ERROR", retry_after=None):
        self.retry_after = retry_after
        self.code = code
        super().__init__(code)


class Task(BaseModel):
    model_config = ConfigDict(strict=True, extra="forbid")
    number: int = Field(ge=1, le=2147483647)
    solution: str = Field(max_length=10000)
    answer: str = Field(min_length=1, max_length=2000)


class Result(BaseModel):
    tasks: list[Task] = Field(max_length=48)


def gemini_limit(response):
    # Only use structured quota metadata, never forward Google's raw error.
    delay = response.headers.get("retry-after", "")
    seconds = int(delay) if re.fullmatch(r"[0-9]{1,9}", delay) else 0
    code = "RATE_LIMIT"
    try:
        details = response.json()["error"]["details"]
    except (ValueError, KeyError, TypeError):
        details = []
    for detail in details if isinstance(details, list) else ():
        if not isinstance(detail, dict):
            continue
        if detail.get("@type") == "type.googleapis.com/google.rpc.RetryInfo":
            delay = str(detail.get("retryDelay", ""))
            if re.fullmatch(r"[0-9]{1,9}(?:[.][0-9]{1,9})?s", delay):
                seconds = max(seconds, math.ceil(float(delay[:-1])))
        if detail.get("@type") != "type.googleapis.com/google.rpc.QuotaFailure":
            continue
        violations = detail.get("violations")
        for item in violations if isinstance(violations, list) else ():
            if not isinstance(item, dict):
                continue
            quota = str(item.get("quotaId", "")).lower()
            if "perday" in quota:
                return ProviderError("GEMINI_DAILY")
            if "perminute" in quota:
                code = "GEMINI_TPM" if "token" in quota else "GEMINI_RPM"
    return ProviderError(code, seconds or None)


async def gemini(image, prompt, model):
    if not re.fullmatch(r"gemini-[0-9.]+-flash(?:-lite)?", model):
        raise ProviderError()
    key = Path(os.getenv("GEMINI_KEY_FILE", "/run/secrets/gemini")).read_text(encoding="utf-8").strip()
    url = f"https://generativelanguage.googleapis.com/v1beta/models/{model}:generateContent"
    payload = {
        "systemInstruction": {"parts": [{"text": prompt}]},
        "contents": [{"role": "user", "parts": [
            {"text": "Analyze the attached screenshot."},
            {"inlineData": {"mimeType": "image/png", "data": base64.b64encode(image).decode("ascii")}},
        ]}],
        "generationConfig": {"responseMimeType": "application/json",
                             "responseJsonSchema": Result.model_json_schema(),
                             "maxOutputTokens": 8192},
    }
    if model == "gemini-3.5-flash-lite":
        level = os.getenv("THINKING_LEVEL", "HIGH").upper()
        if level not in {"MINIMAL", "LOW", "MEDIUM", "HIGH"}:
            raise ProviderError()
        payload["generationConfig"]["thinkingConfig"] = {"thinkingLevel": level}
    async with httpx.AsyncClient(timeout=44, trust_env=False) as client:
        response = await client.post(url, headers={"x-goog-api-key": key}, json=payload)
    if response.status_code == 429:
        raise gemini_limit(response)
    if response.status_code == 503:
        raise ProviderError("GEMINI_UNAVAILABLE", gemini_limit(response).retry_after)
    if response.status_code in (408, 504):
        raise ProviderError("MODEL_TIMEOUT")
    response.raise_for_status()
    candidate = response.json()["candidates"][0]
    if candidate.get("finishReason") != "STOP":
        raise ProviderError()
    return "".join(p["text"] for p in candidate["content"]["parts"] if "text" in p and not p.get("thought"))


PROVIDERS = {"gemini": gemini}


async def solve(image: bytes, mode: str, language: str) -> list[dict]:
    if os.getenv("FREE_TIER_CONFIRMED") != "yes":
        raise ProviderError()
    prompt = (PROMPTS / "base.txt").read_text(encoding="utf-8") + "\n" + (PROMPTS / f"{mode}.txt").read_text(encoding="utf-8")
    prompt += "\nЯзык всех полей ответа — " + ("русский." if language == "ru" else "английский.")
    provider = PROVIDERS[os.getenv("PROVIDER", "gemini")]
    try:
        async with asyncio.timeout(46):
            raw = await provider(image, prompt, os.getenv("MODEL", "gemini-3.5-flash-lite"))
        tasks = Result.model_validate_json(raw).tasks
    except (TimeoutError, httpx.TimeoutException):
        raise ProviderError("MODEL_TIMEOUT") from None
    except (httpx.HTTPError, KeyError, IndexError, ValueError, TypeError):
        raise ProviderError() from None
    if not tasks:
        raise ProviderError("NO_TASKS")
    return [t.model_dump() | ({"solution": ""} if mode == "answers" else {}) for t in tasks]
