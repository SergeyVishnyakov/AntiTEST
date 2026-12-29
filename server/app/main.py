import asyncio
import io
import hashlib
import json
import logging
import re
from datetime import datetime, timezone
from time import perf_counter
from typing import Annotated, Literal
from uuid import UUID

from fastapi import FastAPI, Request
from fastapi.responses import JSONResponse
from PIL import Image
from pydantic import BaseModel, Field, TypeAdapter, ValidationError, field_validator
from python_multipart import MultipartParser
from python_multipart.exceptions import MultipartParseError
from python_multipart.multipart import parse_options_header
from starlette.concurrency import run_in_threadpool
from starlette.requests import ClientDisconnect

from .providers import ProviderError, solve
from .devices import allowed, register
from .security import SolveGate

MAX_IMAGE = 8 * 1024 * 1024
MAX_PIXELS = 10_000_000
MAX_BODY = MAX_IMAGE + 16 * 1024
FIELDS = {b"mode", b"language", b"request_id", b"image"}
BOUNDARY = re.compile(rb"[0-9A-Za-z'()+_,./:=? -]{1,70}\Z")
UPLOAD_TIMEOUT = 30

logging.getLogger("python_multipart.multipart").disabled = True
audit_log = logging.getLogger("aihelper.audit")
audit_log.setLevel(logging.INFO)
audit_log.addHandler(logging.StreamHandler())
audit_log.propagate = False

app = FastAPI(docs_url=None, redoc_url=None, openapi_url=None)
gate = SolveGate(capacity=3, queue_size=3, wait_seconds=8)


class SolveFields(BaseModel):
    mode: Literal["answers", "short", "detailed", "check"]
    language: Literal["ru", "en"]
    request_id: str

    @field_validator("request_id")
    @classmethod
    def validate_request_id(cls, value: str) -> str:
        if str(UUID(value)) != value.lower():
            raise ValueError("Invalid UUID format")
        return value


class Task(BaseModel):
    number: Annotated[int, Field(gt=0, strict=True)]
    solution: str
    answer: str


tasks_adapter = TypeAdapter(Annotated[list[Task], Field(min_length=1)])


class InvalidForm(ValueError):
    pass


class BodyTooLarge(ValueError):
    pass


class FormReader:
    def __init__(self) -> None:
        self.parts: dict[bytes, bytearray] = {}
        self.finished: set[bytes] = set()
        self.complete = False

    def on_part_begin(self) -> None:
        if len(self.parts) >= len(FIELDS):
            raise InvalidForm
        self.headers: dict[bytes, bytes] = {}
        self.header_name = bytearray()
        self.header_value = bytearray()
        self.header_size = 0

    def _append_header(self, target: bytearray, data: bytes, start: int, end: int) -> None:
        self.header_size += end - start
        if self.header_size > 2048:
            raise InvalidForm
        target.extend(memoryview(data)[start:end])

    def on_header_field(self, data: bytes, start: int, end: int) -> None:
        self._append_header(self.header_name, data, start, end)

    def on_header_value(self, data: bytes, start: int, end: int) -> None:
        self._append_header(self.header_value, data, start, end)

    def on_header_end(self) -> None:
        name = bytes(self.header_name).lower()
        if name not in {b"content-disposition", b"content-type"} or name in self.headers:
            raise InvalidForm
        self.headers[name] = bytes(self.header_value)
        self.header_name.clear()
        self.header_value.clear()

    def on_headers_finished(self) -> None:
        disposition, options = parse_options_header(self.headers.get(b"content-disposition"))
        name = options.get(b"name")
        if disposition != b"form-data" or name not in FIELDS or name in self.parts:
            raise InvalidForm
        filename = options.get(b"filename")
        if name == b"image":
            media_type, _ = parse_options_header(self.headers.get(b"content-type"))
            if not filename or media_type.lower() != b"image/png":
                raise InvalidForm
        elif filename is not None:
            raise InvalidForm
        self.name = name
        self.parts[name] = bytearray()

    def on_part_data(self, data: bytes, start: int, end: int) -> None:
        part = self.parts[self.name]
        if len(part) + end - start > (MAX_IMAGE if self.name == b"image" else 64):
            if self.name == b"image":
                raise BodyTooLarge
            raise InvalidForm
        part.extend(memoryview(data)[start:end])

    def on_end(self) -> None:
        self.complete = True

    def on_part_end(self) -> None:
        self.finished.add(self.name)

    def error_context(self) -> tuple[str, str]:
        language = "en" if b"language" in self.finished and self.parts[b"language"] == b"en" else "ru"
        request_id = ""
        if b"request_id" in self.finished:
            try:
                request_id = SolveFields.validate_request_id(self.parts[b"request_id"].decode("ascii"))
            except ValueError:
                pass
        return request_id, language


async def read_form(request: Request, form: FormReader) -> tuple[SolveFields, bytes]:
    content_length = request.headers.get("content-length")
    if content_length is not None:
        if not content_length.isascii() or not content_length.isdecimal():
            raise InvalidForm
        length = content_length.lstrip("0")
        if len(length) > len(str(MAX_BODY)) or int(length or "0") > MAX_BODY:
            raise BodyTooLarge
    content_type = request.headers.get("content-type", "")
    if len(content_type) > 1024:
        raise InvalidForm
    media_type, options = parse_options_header(content_type)
    boundary = options.get(b"boundary", b"")
    if media_type.lower() != b"multipart/form-data" or not BOUNDARY.fullmatch(boundary):
        raise InvalidForm

    callbacks = {name: getattr(form, name) for name in (
        "on_part_begin", "on_header_field", "on_header_value", "on_header_end",
        "on_headers_finished", "on_part_data", "on_part_end", "on_end",
    )}
    parser = MultipartParser(boundary, callbacks)
    received = 0
    async with asyncio.timeout(UPLOAD_TIMEOUT):
        async for chunk in request.stream():
            received += len(chunk)
            if received > MAX_BODY:
                raise BodyTooLarge
            if chunk:
                parser.write(chunk)
    parser.finalize()
    if not form.complete or form.parts.keys() != FIELDS:
        raise InvalidForm
    image = bytes(form.parts.pop(b"image"))
    fields = {name.decode("ascii"): value.decode("ascii") for name, value in form.parts.items()}
    return SolveFields.model_validate(fields), image


def valid_png(data: bytes) -> bool:
    try:
        with Image.open(io.BytesIO(data), formats=["PNG"]) as image:
            if image.width * image.height > MAX_PIXELS or getattr(image, "is_animated", False):
                return False
            image.verify()
        with Image.open(io.BytesIO(data), formats=["PNG"]) as image:
            image.load()
    except (OSError, ValueError, SyntaxError, EOFError, Image.DecompressionBombError):
        return False
    return True


ERRORS = {
    "invalid_request": (400, "Некорректный запрос.", "Invalid request."),
    "upload_timeout": (400, "Время загрузки истекло.", "Upload timed out."),
    "unauthorized": (401, "Требуется действительный токен.", "A valid token is required."),
    "image_too_large": (413, "Изображение или запрос слишком велики.", "The image or request is too large."),
    "invalid_image": (400, "Изображение не читается или превышает допустимый размер.",
                      "The image is unreadable or exceeds the size limit."),
    "MODEL_TIMEOUT": (504, "Модель не ответила вовремя.", "The model timed out."),
    "RATE_LIMIT": (429, "Gemini временно ограничил запросы.", "Gemini rate limit reached."),
    "GEMINI_DAILY": (429, "Исчерпана суточная квота Gemini. Сброс в полночь по тихоокеанскому времени.", "Gemini daily quota exhausted. Resets at midnight Pacific time."),
    "GEMINI_TPM": (429, "Достигнут лимит токенов Gemini за минуту.", "Gemini token limit per minute reached."),
    "GEMINI_RPM": (429, "Достигнут лимит запросов Gemini за минуту.", "Gemini request limit per minute reached."),
    "SERVER_BUSY": (503, "Очередь AntiTEST заполнена. Повторите попытку позже.", "AntiTEST queue is full. Try again later."),
    "QUEUE_TIMEOUT": (503, "Не освободилось место в очереди AntiTEST. Повторите попытку позже.", "AntiTEST queue wait expired. Try again later."),
    "GEMINI_UNAVAILABLE": (503, "Gemini временно недоступен. Попробуйте позже.", "Gemini is temporarily unavailable. Try again later."),
    "NO_TASKS": (200, "На изображении не найдены задания.", "No tasks found in the image."),
    "MODEL_ERROR": (502, "Ошибка модели.", "The model returned an error."),
}


def solve_error(code: str, request_id: str = "", language: str = "ru",
                headers: dict[str, str] | None = None) -> JSONResponse:
    if code not in ERRORS:
        code = "MODEL_ERROR"
    status, russian, english = ERRORS[code]
    if code not in {"SERVER_BUSY", "QUEUE_TIMEOUT"} and headers and "Retry-After" in headers:
        wait = headers["Retry-After"]
        russian += f" Повторите через {wait} с."
        english += f" Retry in {wait} s."
    return JSONResponse(status_code=status, headers=headers, content={
        "status": "error", "request_id": request_id, "error_code": code,
        "message": russian if language == "ru" else english,
    })


@app.get("/api/v1/health")
async def health() -> dict[str, str]:
    return {"status": "ok", "version": "1.0"}


RETRY_DELAY = 2


async def solve_with_retry(request: Request, image: bytes, fields: SolveFields):
    # Keep both attempts within the existing provider deadline.
    async with asyncio.timeout(46) as deadline:
        try:
            return await solve(image, fields.mode, fields.language)
        except ProviderError as error:
            if error.code != "GEMINI_UNAVAILABLE":
                raise
            delay = error.retry_after or RETRY_DELAY
            remaining = deadline.when() - asyncio.get_running_loop().time()
            if delay > 8 or remaining - delay < 15 or await request.is_disconnected():
                raise
        await asyncio.sleep(delay)
        if await request.is_disconnected():
            raise ProviderError("GEMINI_UNAVAILABLE")
        return await solve(image, fields.mode, fields.language)


@app.post("/api/v1/solve")
async def solve_route(request: Request):
    started = perf_counter()
    mode = None
    image_fingerprint = None

    def audit(status, request_id, error_code=None, answer_fingerprint=None):
        elapsed = round((perf_counter() - started) * 1000)
        audit_log.info(json.dumps({
            "event": "solve_error" if error_code else "solve_success",
            "time_utc": datetime.now(timezone.utc).isoformat(),
            "request_id": request_id,
            "mode": mode,
            "http_status": status,
            "error_code": error_code,
            "image_sha256": image_fingerprint,
            "answer_sha256": answer_fingerprint,
            "processing_time_ms": elapsed,
        }, ensure_ascii=True, separators=(",", ":")))
        return elapsed

    def reject(code, request_id="", language="ru", headers=None):
        if code not in ERRORS:
            code = "MODEL_ERROR"
        response = solve_error(code, request_id, language, headers)
        audit(response.status_code, request_id, code)
        return response

    if not await run_in_threadpool(allowed, request.headers.get("authorization", "")):
        return reject("unauthorized", headers={"WWW-Authenticate": "Bearer"})
    admission_error = await gate.wait_for_slot()
    if admission_error:
        return reject(admission_error, headers={"Retry-After": "1"})
    try:
        form = FormReader()
        try:
            fields, image = await read_form(request, form)
        except BodyTooLarge:
            return reject("image_too_large", *form.error_context())
        except TimeoutError:
            return reject("upload_timeout", *form.error_context())
        except (InvalidForm, UnicodeError, ValidationError, MultipartParseError, ClientDisconnect):
            return reject("invalid_request", *form.error_context())
        mode = fields.mode
        image_fingerprint = hashlib.sha256(image).hexdigest()
        if not await run_in_threadpool(valid_png, image):
            return reject("invalid_image", fields.request_id, fields.language)
        try:
            result = await solve_with_retry(request, image, fields)
            tasks = tasks_adapter.validate_python(result)
        except TimeoutError:
            return reject("MODEL_TIMEOUT", fields.request_id, fields.language)
        except ProviderError as error:
            headers = {"Retry-After": str(error.retry_after)} if error.retry_after else None
            return reject(error.code, fields.request_id, fields.language, headers)
        except Exception:
            return reject("MODEL_ERROR", fields.request_id, fields.language)
        payload = [task.model_dump() for task in tasks]
        answer_fingerprint = hashlib.sha256(
            json.dumps(payload, ensure_ascii=False,
                       sort_keys=True, separators=(",", ":")).encode("utf-8")
        ).hexdigest()
        return {
            "status": "success", "request_id": fields.request_id,
            "tasks": payload,
            "processing_time_ms": audit(200, fields.request_id, answer_fingerprint=answer_fingerprint),
        }
    finally:
        gate.release()

app.add_api_route("/api/v1/devices/register", register, methods=["POST"])
