#include "../src/common.h"
#include <roapi.h>
#include <iostream>

// Uses only a synthetic credential and the test executable's own directory.
int wmain(int argc, wchar_t** argv) {
    RoInitialize(RO_INIT_MULTITHREADED);
    const std::wstring mode = argc > 1 ? argv[1] : L"read";
    Settings s = loadSettings();
    if (mode == L"write") {
        s.clientToken = L"synthetic-token-for-portability-test";
        s.tokenServerUrl = s.serverUrl;
        if (!saveSettings(s)) return 1;
    } else if (mode == L"read") {
        if (s.clientToken != L"synthetic-token-for-portability-test" || s.tokenServerUrl != s.serverUrl) return 2;
    } else if (mode == L"locked") {
        wchar_t path[32768];
        GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
        std::wstring file(path);
        file.resize(file.find_last_of(L"\\/") + 1);
        file += L"config.json";
        HANDLE lock = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        if (lock == INVALID_HANDLE_VALUE) return 3;
        bool saved = saveSettings(s);
        CloseHandle(lock);
        if (saved) return 4;
        if (loadSettings().clientToken != s.clientToken) return 5;
    } else if (mode == L"changed-server") {
        s.serverUrl = L"https://example.invalid";
        if (!saveSettings(s) || !loadSettings().clientToken.empty()) return 6;
    } else if (mode == L"defaults") {
        if (!s.clientToken.empty() || s.mockMode || s.hotkey != L"Shift+Q") return 7;
    } else return 8;
    std::cout << "PASS\n";
    RoUninitialize();
}
