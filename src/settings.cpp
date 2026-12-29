#include "common.h"

#include <climits>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <utility>
#include <winrt/Windows.Data.Json.h>

namespace {
using winrt::Windows::Data::Json::JsonObject;
using winrt::Windows::Data::Json::JsonValue;
using winrt::Windows::Data::Json::IJsonValue;

std::filesystem::path configPath() {
    std::wstring executable(32768, L'\0');
    const DWORD length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    if (!length || length >= executable.size()) {
        throw std::wstring(L"Не удалось определить путь к программе.");
    }
    executable.resize(length);
    return std::filesystem::path(executable).parent_path() / L"config.json";
}

bool validColor(const std::wstring& color) {
    return color.size() == 7 && color.front() == L'#'
        && color.find_first_not_of(L"0123456789ABCDEFabcdef", 1) == std::wstring::npos;
}

void validate(const Settings& s) {
    if (s.hotkey.empty() || (s.language != L"ru" && s.language != L"en") || s.captureMonitor.empty()
        || s.scenario < 0 || s.scenario > 6 || s.requestTimeoutSeconds < 1 || s.requestTimeoutSeconds > 3600
        || (s.responseMode != L"short" && s.responseMode != L"detailed"
            && s.responseMode != L"answers" && s.responseMode != L"check")
        || s.fontSize < 4 || s.fontSize > 24 || s.margin < 0 || s.margin > 1000
        || s.maxWidth < 120 || s.maxWidth > 1600
        || s.displaySeconds < 0 || s.displaySeconds > 180
        || s.pageIntervalSeconds < 1 || s.pageIntervalSeconds > 180
        || !(s.backgroundOpacity >= 0.0 && s.backgroundOpacity <= 1.0)
        || !validColor(s.fontColor) || !validColor(s.backgroundColor)
        || (s.position != L"top-left" && s.position != L"top-right"
            && s.position != L"bottom-left" && s.position != L"bottom-right")) {
        throw std::wstring(L"Недопустимое значение в настройках.");
    }
}

int readInt(const JsonObject& object, const wchar_t* name, int fallback) {
    const double value = object.GetNamedNumber(name, fallback);
    if (!std::isfinite(value) || value < INT_MIN || value > INT_MAX || std::trunc(value) != value) {
        throw std::wstring(L"В настройках ожидалось целое число.");
    }
    return static_cast<int>(value);
}

Settings readSettings(std::string bytes) {
    if (bytes.compare(0, 3, "\xEF\xBB\xBF") == 0) {
        bytes.erase(0, 3);
    }
    const auto root = JsonObject::Parse(winrt::to_hstring(bytes));
    const auto overlay = root.GetNamedObject(L"overlay", JsonObject{});
    Settings s;
    s.hotkey = root.GetNamedString(L"hotkey", s.hotkey).c_str();
    s.serverUrl = root.GetNamedString(L"serverUrl", s.serverUrl).c_str();
    s.clientToken = root.GetNamedString(L"clientToken", L"").c_str();
    s.tokenServerUrl = root.GetNamedString(L"tokenServerUrl", L"").c_str();
    if (s.tokenServerUrl != s.serverUrl || s.clientToken.size() > 512 ||
        s.clientToken.find_first_not_of(L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-..~+/=") != std::wstring::npos) {
        s.clientToken.clear();
        s.tokenServerUrl.clear();
    }
    s.responseMode = root.GetNamedString(L"responseMode", s.responseMode).c_str();
    s.language = root.GetNamedString(L"language", s.language).c_str();
    s.captureMonitor = root.GetNamedString(L"captureMonitor", s.captureMonitor).c_str();
    s.scenario = readInt(root, L"scenario", s.scenario);
    s.requestTimeoutSeconds = readInt(root, L"requestTimeoutSeconds", s.requestTimeoutSeconds);
    s.mockMode = root.GetNamedBoolean(L"mockMode", s.mockMode);
    s.fontSize = readInt(overlay, L"fontSize", s.fontSize);
    s.margin = readInt(overlay, L"margin", s.margin);
    s.maxWidth = readInt(overlay, L"maxWidth", s.maxWidth);
    s.displaySeconds = readInt(overlay, L"displaySeconds", s.displaySeconds);
    s.pageIntervalSeconds = readInt(overlay, L"pageIntervalSeconds", s.pageIntervalSeconds);
    s.fontColor = overlay.GetNamedString(L"fontColor", s.fontColor).c_str();
    s.backgroundColor = overlay.GetNamedString(L"backgroundColor", s.backgroundColor).c_str();
    s.position = overlay.GetNamedString(L"position", s.position).c_str();
    s.backgroundOpacity = overlay.GetNamedNumber(L"backgroundOpacity", s.backgroundOpacity);
    s.autoColors = overlay.GetNamedBoolean(L"autoColors", s.autoColors);
    validate(s);
    return s;
}

std::string serialize(const Settings& s) {
    JsonObject root;
    root.SetNamedValue(L"hotkey", JsonValue::CreateStringValue(s.hotkey));
    root.SetNamedValue(L"serverUrl", JsonValue::CreateStringValue(s.serverUrl));
    if (!s.clientToken.empty() && s.tokenServerUrl == s.serverUrl) {
        root.SetNamedValue(L"clientToken", JsonValue::CreateStringValue(s.clientToken));
        root.SetNamedValue(L"tokenServerUrl", JsonValue::CreateStringValue(s.tokenServerUrl));
    }
    root.SetNamedValue(L"responseMode", JsonValue::CreateStringValue(s.responseMode));
    root.SetNamedValue(L"language", JsonValue::CreateStringValue(s.language));
    root.SetNamedValue(L"captureMonitor", JsonValue::CreateStringValue(s.captureMonitor));
    root.SetNamedValue(L"scenario", JsonValue::CreateNumberValue(s.scenario));
    root.SetNamedValue(L"requestTimeoutSeconds", JsonValue::CreateNumberValue(s.requestTimeoutSeconds));
    root.SetNamedValue(L"mockMode", JsonValue::CreateBooleanValue(s.mockMode));
    JsonObject overlay;
    overlay.SetNamedValue(L"fontSize", JsonValue::CreateNumberValue(s.fontSize));
    overlay.SetNamedValue(L"margin", JsonValue::CreateNumberValue(s.margin));
    overlay.SetNamedValue(L"maxWidth", JsonValue::CreateNumberValue(s.maxWidth));
    overlay.SetNamedValue(L"displaySeconds", JsonValue::CreateNumberValue(s.displaySeconds));
    overlay.SetNamedValue(L"pageIntervalSeconds", JsonValue::CreateNumberValue(s.pageIntervalSeconds));
    overlay.SetNamedValue(L"fontColor", JsonValue::CreateStringValue(s.fontColor));
    overlay.SetNamedValue(L"backgroundColor", JsonValue::CreateStringValue(s.backgroundColor));
    overlay.SetNamedValue(L"position", JsonValue::CreateStringValue(s.position));
    overlay.SetNamedValue(L"backgroundOpacity", JsonValue::CreateNumberValue(s.backgroundOpacity));
    overlay.SetNamedValue(L"autoColors", JsonValue::CreateBooleanValue(s.autoColors));
    root.SetNamedValue(L"overlay", overlay.as<IJsonValue>());
    return winrt::to_string(root.Stringify()) + "\n";
}
}

Settings loadSettings() {
    Settings defaults;
    try {
        const auto path = configPath();
        std::error_code error;
        const bool exists = std::filesystem::exists(path, error);
        if (error || !exists) {
            saveSettings(defaults);
            return defaults;
        }
        std::ifstream input(path, std::ios::binary);
        if (!input) return defaults;
        std::string bytes((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
        try {
            return readSettings(std::move(bytes));
        } catch (...) {
            return defaults;
        }
    } catch (...) {
        return defaults;
    }
}

bool saveSettings(const Settings& settings) {
    try {
    validate(settings);
    const auto path = configPath();
    std::string bytes;
    try {
        bytes = serialize(settings);
    } catch (const winrt::hresult_error&) {
        throw std::wstring(L"Не удалось преобразовать настройки в JSON.");
    }
    static std::atomic_uint sequence{0};
    auto temporary = path;
    temporary += L"." + std::to_wstring(GetCurrentProcessId()) + L"."
        + std::to_wstring(GetTickCount64()) + L"." + std::to_wstring(sequence++) + L".tmp";
    if (bytes.size() > MAXDWORD) {
        throw std::wstring(L"Размер настроек превышает допустимый предел.");
    }
    const HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        throw std::wstring(L"Не удалось создать временный файл настроек.");
    }
    DWORD written = 0;
    const bool flushed = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr)
        && written == bytes.size() && FlushFileBuffers(file);
    const bool closed = CloseHandle(file);
    if (!flushed || !closed
        || !MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary.c_str());
        throw std::wstring(L"Не удалось сохранить config.json рядом с программой.");
    }

    return true;
    } catch (...) { return false; }
}

