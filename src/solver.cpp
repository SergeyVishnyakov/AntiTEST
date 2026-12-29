#include "common.h"

#include <winhttp.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <random>
#include <thread>

#pragma comment(lib, "winhttp.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "windowsapp.lib")

using namespace winrt::Windows::Data::Json;
using namespace std::chrono_literals;

namespace {
[[noreturn]] void fail(const wchar_t* message) {
    throw std::wstring(message);
}

constexpr auto timeoutMessage = L"Истекло время ожидания ответа сервера.";
constexpr auto malformedMessage = L"Сервер вернул некорректный JSON-ответ.";

void checkCancellation(const std::atomic_bool* canceled) {
    if (canceled && canceled->load()) fail(L"Запрос отменён.");
}

bool isPng(const std::vector<unsigned char>& image) {
    constexpr unsigned char header[] = {
        137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R'
    };
    return image.size() >= 33 && std::equal(std::begin(header), std::end(header), image.begin())
        && std::any_of(image.begin() + 16, image.begin() + 20, [](auto byte) { return byte != 0; })
        && std::any_of(image.begin() + 20, image.begin() + 24, [](auto byte) { return byte != 0; });
}

} // namespace

std::wstring tokenFromEnvironment() {
    const auto size = GetEnvironmentVariableW(L"AIHELPER_TOKEN", nullptr, 0);
    if (!size) return {};
    std::wstring value(size, L'\0');
    const auto copied = GetEnvironmentVariableW(L"AIHELPER_TOKEN", value.data(), size);
    if (!copied || copied >= size) return {};
    value.resize(copied);
    return value;
}

namespace {
[[noreturn]] void networkError(DWORD error) {
    if (error == ERROR_WINHTTP_TIMEOUT) fail(timeoutMessage);
    if (error == ERROR_WINHTTP_SECURE_FAILURE) fail(L"Не удалось подтвердить безопасность HTTPS-соединения.");
    fail(L"Сервер недоступен. Проверьте подключение к сети и адрес сервера.");
}

struct InternetHandle {
    HINTERNET value;
    ~InternetHandle() { if (value) WinHttpCloseHandle(value); }
};

struct RequestState {
    HANDLE completed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE closed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    DWORD error = ERROR_SUCCESS;
    DWORD bytesRead = 0;

    ~RequestState() {
        if (completed) CloseHandle(completed);
        if (closed) CloseHandle(closed);
    }
};

void CALLBACK requestCallback(HINTERNET, DWORD_PTR context, DWORD status, LPVOID info, DWORD length) {
    auto* state = reinterpret_cast<RequestState*>(context);
    if (!state) return;
    if (status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) {
        SetEvent(state->closed);
        return;
    }
    if (status == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR)
        state->error = static_cast<WINHTTP_ASYNC_RESULT*>(info)->dwError;
    if (status == WINHTTP_CALLBACK_STATUS_READ_COMPLETE) state->bytesRead = length;
    SetEvent(state->completed);
}

struct AsyncRequest {
    HINTERNET value;
    RequestState& state;
    bool waitForClose = false;

    ~AsyncRequest() {
        if (!value) return;
        WinHttpCloseHandle(value);
        if (waitForClose) WaitForSingleObject(state.closed, INFINITE);
    }
};

using Clock = std::chrono::steady_clock;

void checkDeadline(Clock::time_point deadline, const std::atomic_bool* canceled) {
    checkCancellation(canceled);
    if (Clock::now() >= deadline) fail(timeoutMessage);
}

template<class Operation>
void waitForOperation(Operation start, RequestState& state, Clock::time_point deadline,
                      const std::atomic_bool* canceled) {
    checkDeadline(deadline, canceled);
    if (!start()) {
        const auto error = GetLastError();
        checkDeadline(deadline, canceled);
        if (error != ERROR_IO_PENDING) networkError(error);
    }

    for (;;) {
        checkDeadline(deadline, canceled);
        const auto result = WaitForSingleObject(state.completed, 25);
        const auto error = result == WAIT_FAILED ? GetLastError() : ERROR_SUCCESS;
        checkDeadline(deadline, canceled);
        if (result == WAIT_TIMEOUT) continue;
        if (result != WAIT_OBJECT_0) networkError(error);
        if (state.error != ERROR_SUCCESS) networkError(state.error);
        return;
    }
}

struct Response {
    DWORD status = 0;
    std::string body;
};

bool hasApiErrorBody(DWORD status) {
    return status == 429 || status == 503;
}

struct ApiError : std::wstring {
    explicit ApiError(std::wstring text) : std::wstring(std::move(text)) {}
};

Response request(const Settings& settings, const wchar_t* method, const wchar_t* path,
                 std::wstring headers, const std::string& body, const std::atomic_bool* canceled,
                 std::wstring_view bearer = {}) {
    checkCancellation(canceled);
    URL_COMPONENTS url{};
    url.dwStructSize = sizeof(url);
    url.dwHostNameLength = url.dwUrlPathLength = url.dwExtraInfoLength = DWORD(-1);
    url.dwUserNameLength = url.dwPasswordLength = DWORD(-1);
    if (!WinHttpCrackUrl(settings.serverUrl.c_str(), 0, 0, &url) ||
        url.nScheme != INTERNET_SCHEME_HTTPS || !url.dwHostNameLength ||
        url.dwUserNameLength || url.dwPasswordLength || url.dwExtraInfoLength ||
        (url.dwUrlPathLength && std::wstring_view(url.lpszUrlPath, url.dwUrlPathLength) != L"/"))
        fail(L"Укажите базовый HTTPS-адрес сервера без пути и параметров.");

    if (body.size() > MAXDWORD) fail(L"Изображение слишком большое.");
    const auto seconds = std::clamp(settings.requestTimeoutSeconds, 1, INT_MAX / 1000);
    const auto deadline = Clock::now() + std::chrono::seconds(seconds);
    InternetHandle session{WinHttpOpen(L"AntiTEST/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                       WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC)};
    if (!session.value) networkError(GetLastError());
    const int milliseconds = seconds * 1000;
    checkDeadline(deadline, canceled);
    if (!WinHttpSetTimeouts(session.value, milliseconds, milliseconds, milliseconds, milliseconds))
        networkError(GetLastError());

    std::wstring host(url.lpszHostName, url.dwHostNameLength);
    checkDeadline(deadline, canceled);
    InternetHandle connection{WinHttpConnect(session.value, host.c_str(), url.nPort, 0)};
    if (!connection.value) networkError(GetLastError());

    RequestState state;
    std::array<char, 8192> buffer;
    checkDeadline(deadline, canceled);
    AsyncRequest call{WinHttpOpenRequest(connection.value, method, path, nullptr, WINHTTP_NO_REFERER,
                                         WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE), state};
    if (!call.value || !state.completed || !state.closed) networkError(GetLastError());

    DWORD disabled = WINHTTP_DISABLE_REDIRECTS;
    DWORD_PTR context = reinterpret_cast<DWORD_PTR>(&state);
    checkDeadline(deadline, canceled);
    if (!WinHttpSetOption(call.value, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) ||
        !WinHttpSetOption(call.value, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context)))
        networkError(GetLastError());

    if (WinHttpSetStatusCallback(call.value, requestCallback,
            WINHTTP_CALLBACK_FLAG_SENDREQUEST_COMPLETE | WINHTTP_CALLBACK_FLAG_HEADERS_AVAILABLE |
            WINHTTP_CALLBACK_FLAG_READ_COMPLETE | WINHTTP_CALLBACK_FLAG_REQUEST_ERROR |
            WINHTTP_CALLBACK_FLAG_HANDLES, 0) == WINHTTP_INVALID_STATUS_CALLBACK)
        networkError(GetLastError());
    call.waitForClose = true;

    headers += L"Accept: application/json\r\n";
    if (std::wstring_view(method) == L"POST") {
        if (!bearer.empty() && bearer.find_first_of(L"\r\n") != std::wstring_view::npos)
            fail(L"Недопустимое значение токена клиента.");
        if (!bearer.empty()) {
            headers += L"Authorization: Bearer ";
            headers += bearer;
            headers += L"\r\n";
        }
    }
    const auto size = static_cast<DWORD>(body.size());
    waitForOperation([&] {
        return WinHttpSendRequest(call.value, headers.c_str(), DWORD(-1),
                                  size ? const_cast<char*>(body.data()) : nullptr, size, size, context);
    }, state, deadline, canceled);
    waitForOperation([&] { return WinHttpReceiveResponse(call.value, nullptr); }, state, deadline, canceled);

    Response response;
    checkDeadline(deadline, canceled);
    DWORD statusSize = sizeof(response.status);
    if (!WinHttpQueryHeaders(call.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &response.status, &statusSize, WINHTTP_NO_HEADER_INDEX))
        networkError(GetLastError());
    checkDeadline(deadline, canceled);
    const bool success = response.status == HTTP_STATUS_OK;
    if (!success && !(hasApiErrorBody(response.status) && std::wstring_view(method) == L"POST"))
        return response;

    for (;;) {
        waitForOperation([&] {
            return WinHttpReadData(call.value, buffer.data(), static_cast<DWORD>(buffer.size()), nullptr);
        }, state, deadline, canceled);
        if (!state.bytesRead) break;
        response.body.append(buffer.data(), state.bytesRead);
        if (response.body.size() > 8 * 1024 * 1024) {
            if (success) fail(L"Ответ сервера слишком большой.");
            response.body.clear();
            break;
        }
    }
    return response;
}

std::wstring decode(const std::string& text) {
    if (text.empty()) return {};
    const auto size = static_cast<int>(text.size());
    const int chars = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, nullptr, 0);
    if (!chars) fail(L"Ответ сервера содержит некорректный UTF-8.");
    std::wstring decoded(chars, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, decoded.data(), chars))
        fail(L"Ответ сервера содержит некорректный UTF-8.");
    if (!decoded.empty() && decoded.front() == L'\uFEFF') decoded.erase(0, 1);
    return decoded;
}

[[noreturn]] void httpError(DWORD status) {
    switch (status) {
    case 400: fail(L"Сервер отклонил запрос (400).");
    case 401: fail(L"Для доступа к API требуется действительный токен клиента (401).");
    case 403: fail(L"Доступ к API запрещён (403). Проверьте токен клиента.");
    case 413: fail(L"Изображение слишком большое (413).");
    case 429: fail(L"Gemini ограничил число запросов (429). Повторите попытку позже.");
    case 500: fail(L"Внутренняя ошибка сервера (500). Повторите попытку позже.");
    case 502: fail(L"Сервер получил некорректный ответ от вышестоящего сервиса (502).");
    case 503: fail(L"Сервер занят или временно недоступен (503). Повторите попытку позже.");
    case 504: fail(timeoutMessage);
    default: throw L"Сервер вернул HTTP " + std::to_wstring(status) + L".";
    }
}

std::wstring mockSolve(int scenario, const std::atomic_bool& canceled) {
    std::mt19937 random(std::random_device{}());
    const auto delay = std::chrono::milliseconds(std::uniform_int_distribution<int>(2000, 5000)(random));
    const auto deadline = Clock::now() + delay;
    while (Clock::now() < deadline) {
        checkCancellation(&canceled);
        std::this_thread::sleep_until(std::min(deadline, Clock::now() + 25ms));
    }
    checkCancellation(&canceled);

    switch (scenario) {
    case 0:
        return L"1. Решим уравнение 3x − 6 = 120. Прибавим 6 к обеим частям и разделим на 3.\n42";
    case 1:
        return L"1. Кинетическая энергия тела массой 6 кг при скорости 2 м/с равна Eₖ = mv²/2. "
               L"Подставим значения: 6 × 2² / 2 = 12 Дж.\n12 Дж";
    case 2:
        return L"1. Какая планета ближе всех к Солнцу?\nБ — Меркурий.\n\n"
               L"2. Какой газ составляет большую часть атмосферы Земли?\nВ — азот.\n\n"
               L"3. Сколько градусов в прямом угле?\nА — 90°.";
    case 3: {
        std::wstring result = L"1. Найдём сумму квадратов целых чисел от 1 до 45.\n"
            L"Будем вычислять частичные суммы Sₙ. Начинаем с S₀ = 0, затем на каждом шаге "
            L"прибавляем квадрат очередного числа по формуле Sₙ = Sₙ₋₁ + n².\n\n";
        int sum = 0;
        for (int n = 1; n <= 45; ++n) {
            checkCancellation(&canceled);
            const auto term = std::to_wstring(n);
            result += L"Шаг " + term + L". Возводим " + term + L" в квадрат и прибавляем "
                L"полученное значение к сумме предыдущих квадратов: " + std::to_wstring(sum)
                + L" + " + std::to_wstring(n * n);
            sum += n * n;
            result += L" = " + std::to_wstring(sum) + L".\n";
        }
        return result + L"\nПроверка по формуле n(n + 1)(2n + 1) / 6: "
            L"45 × 46 × 91 / 6 = 31 395.\n31 395";
    }
    case 4:
        return L"1. При α = 2 и β = 3 вычислим α² + β³. Получаем 2² + 3³ = 4 + 27.\n31";
    case 5: httpError(500);
    case 6: fail(timeoutMessage);
    default: fail(L"Неизвестный сценарий имитации.");
    }
}

std::wstring_view stripAnswerPrefix(std::wstring_view answer) {
    constexpr std::wstring_view russian = L"Ответ:";
    constexpr std::wstring_view english = L"Answer:";
    for (;;) {
        const auto start = answer.find_first_not_of(L" \t\r\n\u00A0");
        if (start == std::wstring_view::npos) return {};
        answer.remove_prefix(start);
        if (answer.substr(0, russian.size()) == russian) answer.remove_prefix(russian.size());
        else if (answer.substr(0, english.size()) == english) answer.remove_prefix(english.size());
        else return answer;
    }
}
} // namespace

std::wstring parseResponse(const std::wstring& json, const std::wstring& id) {
    if (json.find_first_not_of(L" \n\r\t") == std::wstring::npos)
        fail(L"Сервер вернул пустой ответ.");

    try {
        const auto payload = JsonObject::Parse(json);
        if (std::wstring_view(payload.GetNamedString(L"request_id")) != id)
            fail(L"Сервер вернул другой идентификатор запроса.");

        const auto status = payload.GetNamedString(L"status");
        if (status == L"error") {
            if (payload.GetNamedString(L"error_code").empty()) fail(malformedMessage);
            const auto message = payload.GetNamedString(L"message");
            std::wstring detail;
            const std::wstring_view text(message);
            for (size_t i = 0, count = 0; i < text.size() && count < 300; ++i) {
                const wchar_t ch = text[i];
                if (ch < L' ' || ch == L'\x7f' || IS_LOW_SURROGATE(ch)) continue;
                if (IS_HIGH_SURROGATE(ch)) {
                    if (i + 1 >= text.size() || !IS_LOW_SURROGATE(text[i + 1])) continue;
                    detail += ch;
                    detail += text[++i];
                } else {
                    detail += ch;
                }
                ++count;
            }
            if (detail.empty()) fail(L"Сервер не смог обработать запрос.");
            throw ApiError(L"Ошибка сервера: " + detail);
        }

        if (status != L"success") fail(malformedMessage);
        const double processingTime = payload.GetNamedNumber(L"processing_time_ms");
        if (!std::isfinite(processingTime) || processingTime < 0) fail(malformedMessage);

        if (!payload.HasKey(L"tasks")) fail(L"Сервер не вернул ни одной задачи.");
        const auto tasks = payload.GetNamedArray(L"tasks");
        if (!tasks.Size()) fail(L"Сервер не вернул ни одной задачи.");

        std::wstring text;
        for (const auto& value : tasks) {
            const auto task = value.GetObject();
            const auto number = task.GetNamedNumber(L"number");
            if (!std::isfinite(number) || number < 1 || number > INT_MAX || number != std::floor(number))
                fail(malformedMessage);

            const auto solution = task.GetNamedString(L"solution");
            const auto rawAnswer = task.GetNamedString(L"answer");
            const auto answer = stripAnswerPrefix(rawAnswer);
            if (solution.empty() && answer.empty()) fail(malformedMessage);
            if (!text.empty()) text += L"\n\n";
            text += std::to_wstring(static_cast<int>(number)) + L".";
            if (!solution.empty()) text += L" " + std::wstring(solution);
            if (!answer.empty()) {
                text += solution.empty() ? L" " : L"\n";
                text += answer;
            }
        }
        return text;
    } catch (const winrt::hresult_error&) {
        fail(malformedMessage);
    }
}

std::wstring parseSolveResponse(DWORD status, const std::string& body, const std::wstring& id) {
    if (status == HTTP_STATUS_OK) return parseResponse(decode(body), id);
    if (hasApiErrorBody(status)) {
        try {
            parseResponse(decode(body), id);
        } catch (const ApiError&) {
            throw;
        } catch (const std::wstring&) {
            // The body failed validation. Show the HTTP status message below.
        }
    }
    httpError(status);
}

std::wstring registerDevice(const Settings& settings, const std::wstring& code) {
    JsonObject body;
    body.SetNamedValue(L"code", JsonValue::CreateStringValue(code));
    const auto response = request(settings, L"POST", L"/api/v1/devices/register",
        L"Content-Type: application/json\r\n", winrt::to_string(body.Stringify()), nullptr);
    if (response.status != HTTP_STATUS_OK) fail(L"Device registration failed. Check the code or connection.");
    const auto payload = JsonObject::Parse(decode(response.body));
    auto token = std::wstring(payload.GetNamedString(L"token"));
    if (token.empty() || token.size() > 512) fail(L"Invalid device registration response.");
    return token;
}

bool health(const Settings& settings) {
    if (settings.mockMode) return true;
    try {
        const auto response = request(settings, L"GET", L"/api/v1/health", {}, {}, nullptr);
        if (response.status != HTTP_STATUS_OK) return false;
        const auto payload = JsonObject::Parse(decode(response.body));
        return payload.GetNamedString(L"status") == L"ok" && !payload.GetNamedString(L"version").empty();
    } catch (...) {
        return false;
    }
}

std::wstring solve(const Settings& settings, const std::vector<unsigned char>& image, std::atomic_bool& canceled,
                   std::wstring_view clientToken) {
    checkCancellation(&canceled);
    if (!isPng(image)) fail(L"Изображение должно быть в формате PNG.");
    if (settings.mockMode) return mockSolve(settings.scenario, canceled);

    if (settings.responseMode != L"answers" && settings.responseMode != L"short" &&
        settings.responseMode != L"detailed" && settings.responseMode != L"check")
        fail(L"Неизвестный режим ответа.");
    if (settings.language != L"ru" && settings.language != L"en") fail(L"Неизвестный язык ответа.");

    GUID guid{};
    wchar_t guidText[39]{};
    if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, guidText, ARRAYSIZE(guidText)))
        fail(L"Не удалось создать идентификатор запроса.");
    const std::wstring id(guidText + 1, 36);
    const std::wstring boundary = L"AntiTEST-" + id;
    const std::string delimiter = "--" + winrt::to_string(boundary);

    std::string body;
    const auto field = [&](const char* name, const std::wstring& text) {
        body += delimiter + "\r\nContent-Disposition: form-data; name=\"" + name + "\"\r\n\r\n";
        body += winrt::to_string(text);
        body += "\r\n";
    };
    field("mode", settings.responseMode);
    field("language", settings.language);
    field("request_id", id);
    body += delimiter + "\r\nContent-Disposition: form-data; name=\"image\"; filename=\"image.png\"\r\n"
        "Content-Type: image/png\r\n\r\n";
    body.append(reinterpret_cast<const char*>(image.data()), image.size());
    body += "\r\n" + delimiter + "--\r\n";

    
    const auto response = request(settings, L"POST", L"/api/v1/solve",
        L"Content-Type: multipart/form-data; boundary=" + boundary + L"\r\n", body, &canceled, clientToken);
    checkCancellation(&canceled);
    return parseSolveResponse(response.status, response.body, id);
}



