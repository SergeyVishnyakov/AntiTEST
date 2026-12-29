#pragma once

#include <windows.h>
#include <atomic>
#include <string>
#include <string_view>
#include <vector>

struct Settings {
    std::wstring clientToken;
    std::wstring tokenServerUrl;
    std::wstring hotkey = L"Shift+Q";
    std::wstring serverUrl = L"https://aihelper.taildbc36c.ts.net";
    std::wstring responseMode = L"answers";
    std::wstring language = L"ru";
    std::wstring captureMonitor = L"active";
    std::wstring fontColor = L"#FFFFFF";
    std::wstring backgroundColor = L"#000000";
    std::wstring position = L"top-left";
    int scenario = 0;
    int requestTimeoutSeconds = 60;
    int fontSize = 10;
    int margin = 15;
    int maxWidth = 120;
    int displaySeconds = 3;
    int pageIntervalSeconds = 12;
    bool mockMode = false;
    bool autoColors = true;
    double backgroundOpacity = 0.2;
};

Settings loadSettings();
bool saveSettings(const Settings& settings);
void showOverlay(HMONITOR monitor, const Settings& settings, const std::wstring& text, bool pending);
void hideOverlay();
HWND overlayHandle();
std::wstring solve(const Settings& settings, const std::vector<unsigned char>& image, std::atomic_bool& canceled,
                   std::wstring_view clientToken = {});
std::wstring tokenFromEnvironment();
bool health(const Settings& settings);

std::wstring registerDevice(const Settings& settings, const std::wstring& code);
